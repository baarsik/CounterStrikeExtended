// Turns on ladders: who may climb when, as a table of requests and replies, and
// simulated players that routes lead over the ladders of a synthetic map, among
// people that stand on them, climb against them or come and go at random.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "ladder_climber.h"
#include "map/bsp.h"
#include "map/ladders.h"
#include "map/live.h"
#include "map/movement.h"
#include "map/navgraph.h"
#include "map/route.h"
#include "map_fixture.h"

namespace {

using namespace cse::botbrain;
using namespace botbrain_fixture;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "ladder_turn_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr int Ours = BB_TEAM_TERRORIST;
constexpr int Theirs = BB_TEAM_CT;
// Any time but 0.
constexpr float StartTime = 100.0f;

// A platform too high to jump onto with a ladder at its west side.
constexpr float Top = 168.0f;
constexpr float PlatformWest = 200.0f;
const TestBox Platform { PlatformWest, -200.0f, 500.0f, 200.0f, Top };
const TestBrush WestLadder { { 196.0f, -16.0f, 0.0f }, { 200.0f, 16.0f, Top }, "func_ladder", "" };
// Where a climber of it hangs.
constexpr float ClimberX = 182.0f;
constexpr Vec3 Foot(ClimberX, 0.0f, 0.0f);

// A player that a route leads, or a person.
struct Member {
    int entity = 0;
    int team = Ours;
    // Gone from the world, and not led.
    bool alive = true;
    bool person = false;
    // A person's speed up or down the ladder; it stays where it is in every other
    // way.
    float climbs = 0.0f;
    std::uint32_t flags = BB_MOVEMENT_LADDER_TURNS;
    bool hasGoal = false;
    Vec3 goal;
    PlayerMoveState state;
    bool onLadder = false;
    Route route;
    RouteInput input;
    RouteOutput output;
    ClimberView view;
    std::vector<bb_route_event> events;

    Vec3 Feet() const {
        return Vec3(state.origin.x, state.origin.y, PlayerMover::FeetZ(state));
    }

    bool Hangs() const {
        return onLadder && !state.onGround;
    }

    bool At(const Vec3 &place) const {
        constexpr float ArriveDistance = 32.0f;
        const Vec3 feet = Feet();
        return state.onGround && Length2D(feet - place) <= ArriveDistance && std::fabs(feet.z - place.z) <= 1.0f;
    }

    int Count(bb_route_event_kind kind, bb_route_cause cause) const {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [kind, cause](const bb_route_event &event) {
            return event.kind == kind && event.cause == cause && event.move == static_cast<int>(NavMove::Ladder);
        }));
    }
};

// Players in one map, that block each other's way as boxes.
class Crowd {
public:
    explicit Crowd(const std::vector<TestBox> &boxes = { Platform },
        const std::vector<TestBrush> &ladders = { WestLadder }) {
        const std::vector<std::uint8_t> file = BoxesMap(boxes, ladders);
        std::string error;
        CHECK(map.Load(file.data(), file.size(), error));
        graph.Build(map, NavBuildParams());
        m_boxes = LadderBoxes(map);
        // Nobody drops instead of climbing: falling this fast hurts.
        params.maxSafeFallSpeed = 150.0f;
        params.frameSeconds = 0.02f;
    }

    Member &Add(int entity, const Vec3 &feet, int team = Ours) {
        members.push_back(std::make_unique<Member>());
        Member &member = *members.back();
        member.entity = entity;
        member.team = team;
        Place(member, feet);
        return member;
    }

    // A bot on its way to goal.
    Member &AddBot(int entity, const Vec3 &feet, const Vec3 &goal) {
        Member &member = Add(entity, feet);
        member.hasGoal = true;
        member.goal = goal;
        return member;
    }

    // A person on the ladder, this high up it.
    Member &AddClimber(int entity, float height, int team = Ours) {
        Member &member = Add(entity, Vec3(ClimberX, 0.0f, height), team);
        member.person = true;
        member.onLadder = true;
        member.state.onGround = false;
        return member;
    }

    void Place(Member &member, const Vec3 &feet) const {
        member.state = PlayerMoveState();
        member.state.origin = feet + Vec3(0.0f, 0.0f, StandingHalfHeight);
        member.state.onGround = true;
        member.onLadder = false;
    }

    // Tells the world where everybody is.
    void Tell() {
        std::vector<bb_player_state> players;
        for (const std::unique_ptr<Member> &member : members) {
            bb_player_state player {};
            player.entity_index = member->entity;
            player.team = member->team;
            player.flags = (member->alive ? BB_PLAYER_ALIVE : 0u) | (member->onLadder ? BB_PLAYER_ON_LADDER : 0u)
                | (member->state.onGround ? BB_PLAYER_ON_GROUND : 0u) | (member->state.ducked ? BB_PLAYER_DUCKING : 0u);
            player.origin = ToBbVec3(member->state.origin);
            player.velocity = ToBbVec3(member->state.velocity);
            players.push_back(player);
        }

        live.ladders.SetPlayers(graph, players.data(), players.size(), time);
    }

    void Update(Member &member) {
        // Short, for it goes straight there: nobody here frees one from a corner.
        constexpr float Reach = 24.0f;
        if (member.hasGoal) {
            member.route.SetGoal(member.goal);
        } else {
            member.route.Clear();
        }

        RouteInput &input = member.input;
        input = RouteInput();
        input.feet = member.Feet();
        input.velocity = member.state.velocity;
        input.onGround = member.state.onGround;
        input.onLadder = member.onLadder;
        input.time = time;
        input.reach = Reach;
        input.movement = params;
        input.flags = member.flags;
        input.eye = member.state.origin;
        input.pitch = member.view.pitch;
        input.yaw = member.view.yaw;
        input.entity = member.entity;
        input.team = member.team;
        member.route.Update(graph, input, member.output, &map, &live);
        if (member.output.event.kind != BB_ROUTE_EVENT_NONE) {
            member.events.push_back(member.output.event);
        }
    }

    // Moves a member one frame as its route asks, or a person along its ladder.
    void Move(Member &member) {
        constexpr float DegreesPerRadian = 57.2957795f;
        const PlayerMoveState before = member.state;
        if (member.person) {
            const float height = member.Feet().z;
            const bool ends = member.climbs > 0.0f ? height >= Top - 1.0f : height <= 1.0f;
            member.state.velocity = Vec3(0.0f, 0.0f, ends ? 0.0f : member.climbs);
            member.state.origin = member.state.origin + member.state.velocity * params.frameSeconds;
        } else {
            const RouteOutput &output = member.output;
            MoveInput keys;
            const Vec3 way = output.goal - member.input.feet;
            if (output.steering) {
                keys.yaw = output.moveYaw;
                keys.forward = output.moveSpeed;
                keys.jump = output.jump;
            } else if (output.hasPath && Length2D(way) > 1.0f) {
                // One that a wall stops has cut a corner: back to it.
                constexpr float StoppedSpeed = 1.0f;
                const std::vector<NavWaypoint> &points = member.route.Points();
                const std::size_t next = member.route.Next();
                const bool stopped = Length2D(member.state.velocity) < StoppedSpeed && next > 0 && next < points.size();
                const Vec3 corner = stopped ? points[next - 1].point - member.input.feet : Vec3();
                const Vec3 heading = Length2D(corner) > 1.0f ? corner : way;
                keys.yaw = std::atan2(heading.y, heading.x) * DegreesPerRadian;
                keys.forward = params.maxSpeed;
            }

            if (!output.steering || output.walks) {
                keys.yaw = StepAround(member, keys.yaw);
            }

            keys.duck = output.duck;
            member.view.Follow(output, params.frameSeconds);
            if (!output.aims) {
                // It looks where it goes.
                member.view.pitch = 0.0f;
                member.view.yaw = keys.yaw;
            }

            member.onLadder =
                ClimbStep(map, m_boxes, member.view, keys, params.frameSeconds, member.state, TraceMask::Movement);
            if (!member.onLadder) {
                PlayerMover(map, params, TraceMask::Movement).Step(member.state, keys);
            }
        }

        KeepOut(member, before);
    }

    void Frame() {
        Tell();
        for (const std::unique_ptr<Member> &member : members) {
            if (!member->alive) {
                continue;
            }

            if (!member->person) {
                Update(*member);
            }

            Move(*member);
        }

        time += params.frameSeconds;
    }

    void Run(float seconds) {
        const float end = time + seconds;
        while (time < end) {
            Frame();
        }
    }

    // Whether anybody hangs on a ladder going up while another goes down.
    bool Meets() const {
        bool up = false;
        bool down = false;
        for (const std::unique_ptr<Member> &member : members) {
            if (member->alive && !member->person && member->Hangs()) {
                (member->goal.z > Top * 0.5f ? up : down) = true;
            }
        }

        return up && down;
    }

    Bsp map;
    NavGraph graph;
    NavLive live;
    MovementParams params;
    float time = StartTime;
    std::vector<std::unique_ptr<Member>> members;

private:
    static bool Overlap(const PlayerMoveState &left, const PlayerMoveState &right) {
        constexpr float Width = 2.0f * HullHalfWidth;
        constexpr float Height = 2.0f * StandingHalfHeight;
        const Vec3 apart = left.origin - right.origin;
        return std::fabs(apart.x) < Width && std::fabs(apart.y) < Width && std::fabs(apart.z) < Height;
    }

    // Bends the way of a player that walks around teammates close ahead of it, as
    // the game's host does; straight ahead, to the right.
    float StepAround(const Member &member, float yaw) const {
        constexpr float PersonalSpace = 80.0f;
        constexpr float BodyRadius = 40.0f;
        constexpr float DegreesPerRadian = 57.2957795f;
        const Vec3 move(std::cos(yaw / DegreesPerRadian), std::sin(yaw / DegreesPerRadian), 0.0f);
        const Vec3 left(-move.y, move.x, 0.0f);
        Vec3 bent = move;
        for (const std::unique_ptr<Member> &other : members) {
            const Vec3 toMate = other->state.origin - member.state.origin;
            const float distance = Length2D(toMate);
            const float aside = Dot(toMate, left);
            if (other.get() != &member && other->alive && other->team == member.team && distance < PersonalSpace
                && Dot(toMate, move) > 0.0f && std::fabs(aside) < BodyRadius) {
                bent = bent + left * ((aside > 0.0f ? -1.0f : 1.0f) * (1.0f - distance / PersonalSpace));
            }
        }

        return std::atan2(bent.y, bent.x) * DegreesPerRadian;
    }

    bool Bumps(const Member &member, const PlayerMoveState &before) const {
        return std::any_of(members.begin(), members.end(), [&](const std::unique_ptr<Member> &other) {
            return other.get() != &member && other->alive && Overlap(member.state, other->state)
                && !Overlap(before, other->state);
        });
    }

    // Has a member that moved into another one slide along it, or stay.
    void KeepOut(Member &member, const PlayerMoveState &before) const {
        if (!Bumps(member, before)) {
            return;
        }

        // Without what of the move goes north, east, or up.
        const PlayerMoveState moved = member.state;
        const Vec3 keeps[] = { { 1.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 1.0f }, { 1.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } };
        for (const Vec3 &kept : keeps) {
            const auto slide = [&kept](const Vec3 &value) {
                return Vec3(value.x * kept.x, value.y * kept.y, value.z * kept.z);
            };
            member.state = moved;
            member.state.origin = before.origin + slide(moved.origin - before.origin);
            member.state.velocity = slide(moved.velocity);
            // Not into a corner that the whole move went round.
            const Vec3 &place = member.state.origin;
            const Hull hull = member.state.ducked ? Hull::Ducking : Hull::Standing;
            if (!Bumps(member, before) && !map.Trace(place, place, hull, TraceMask::Movement).startSolid) {
                return;
            }
        }

        member.state.origin = before.origin;
        member.state.velocity = Vec3();
    }

    std::vector<LadderBox> m_boxes;
};

// Asks for turns on ladder 0, whose foot is at height 0.
class Desk {
public:
    LadderReply Ask(int entity, bool up, float time, int team = Ours, int ladder = 0) {
        LadderRequest request;
        request.entity = entity;
        request.team = team;
        request.ladder = ladder;
        request.up = up;
        request.entry = up ? Foot : Vec3(ClimberX, 0.0f, Top);
        request.climbSeconds = 1.0f;
        return crowd.live.ladders.Request(request, time);
    }

    // Puts a player on the ladder this high up it.
    Member &Climber(int entity, float height, float speed = 0.0f, int team = Ours) {
        Member &member = crowd.AddClimber(entity, height, team);
        member.state.velocity.z = speed;
        return member;
    }

    void Tell(float time) {
        crowd.time = time;
        crowd.Tell();
    }

    Crowd crowd;
};

void TestPlayersOnLadders() {
    Desk desk;
    const LadderTurns &turns = desk.crowd.live.ladders;
    CHECK(!turns.Active(StartTime));
    desk.Climber(1, 60.0f);
    desk.Climber(2, 120.0f, 100.0f);
    desk.Climber(3, 100.0f, -100.0f, Theirs);
    // Dead, not playing, not on a ladder, not at one, and nowhere.
    desk.Climber(4, 60.0f).alive = false;
    desk.Climber(5, 60.0f, 0.0f, BB_TEAM_SPECTATOR);
    desk.Climber(6, 60.0f).onLadder = false;
    desk.Climber(7, 60.0f).state.origin.x -= 100.0f;
    desk.Climber(8, 60.0f).state.velocity.x = std::numeric_limits<float>::quiet_NaN();
    desk.Climber(9, 60.0f).state.origin.y = std::numeric_limits<float>::infinity();
    desk.Tell(StartTime);
    CHECK(turns.Active(StartTime) && turns.Active(StartTime + 0.4f));
    CHECK(!turns.Active(StartTime + 0.6f) && !turns.Active(StartTime - 0.1f));
    CHECK(turns.Players().size() == 3);
    if (turns.Players().size() == 3) {
        CHECK(turns.Players()[0].motion == LadderMotion::Still && turns.Players()[0].feet.z == 60.0f);
        CHECK(turns.Players()[1].motion == LadderMotion::Up && turns.Players()[1].left == Top - 120.0f);
        CHECK(turns.Players()[2].motion == LadderMotion::Down && turns.Players()[2].left == 100.0f);
    }

    // Who of the team is nearest ahead.
    const auto ahead = [&turns](int entity, int team, float height, bool up) {
        const LadderPlayer *player = turns.Ahead(entity, team, 0, Vec3(ClimberX, 0.0f, height), up);
        return player != nullptr ? player->entity : 0;
    };
    CHECK(ahead(10, Ours, 0.0f, true) == 1 && ahead(10, Ours, 60.0f, true) == 2);
    CHECK(ahead(10, Ours, 150.0f, false) == 2 && ahead(2, Ours, 150.0f, false) == 1);
    CHECK(ahead(10, Ours, 130.0f, true) == 0 && ahead(10, Theirs, 0.0f, true) == 3);

    // One that stays has stood since it was first seen so, until it moves.
    desk.Tell(StartTime + 5.0f);
    CHECK(turns.Players()[0].stillSince == StartTime);
    desk.crowd.members[0]->state.velocity.z = 50.0f;
    desk.Tell(StartTime + 6.0f);
    desk.crowd.members[0]->state.velocity.z = 10.0f;
    desk.Tell(StartTime + 7.0f);
    CHECK(turns.Players()[0].stillSince == StartTime + 7.0f);

    // No more than a server has.
    constexpr int TooMany = 100;
    for (int entity = 10; entity < TooMany; entity++) {
        desk.Climber(entity, 60.0f);
    }

    desk.Tell(StartTime + 8.0f);
    CHECK(turns.Players().size() == 32);
}

void TestTurns() {
    // First come first served, however often the others ask, and the other way
    // waits until the ladder is free.
    {
        Desk desk;
        desk.Tell(StartTime);
        CHECK(desk.Ask(1, true, StartTime).go);
        CHECK(!desk.Ask(2, false, StartTime + 0.1f).go);
        const LadderReply second = desk.Ask(3, true, StartTime + 0.2f);
        CHECK(!second.go && second.ahead == 0);
        CHECK(!desk.Ask(4, true, StartTime + 0.3f).go);
        const LadderReply waits = desk.Ask(4, true, StartTime + 0.4f);
        // One is getting on, and two climb before it, one of them its way.
        CHECK(!waits.go && waits.ahead == 1 && waits.freeIn == 3.0f);
        CHECK(desk.Ask(1, true, StartTime + 0.4f).go);
        desk.crowd.live.ladders.Release(1);
        CHECK(!desk.Ask(3, true, StartTime + 0.4f).go);
        CHECK(desk.Ask(2, false, StartTime + 0.4f).go);
        CHECK(!desk.Ask(3, true, StartTime + 0.4f).go);
    }

    // Of two that came at once the lower number is first.
    {
        Desk desk;
        desk.Tell(StartTime);
        CHECK(desk.Ask(9, true, StartTime).go);
        CHECK(!desk.Ask(5, false, StartTime).go && !desk.Ask(3, false, StartTime).go);
        desk.crowd.live.ladders.Release(9);
        CHECK(!desk.Ask(5, false, StartTime).go && desk.Ask(3, false, StartTime).go);
    }

    // One follows another that got on once that is far enough ahead and goes on.
    for (const bool up : { true, false }) {
        for (const float gap : { 99.0f, 100.0f }) {
            for (const float speed : { 200.0f, 0.0f, -200.0f }) {
                Desk desk;
                desk.Tell(StartTime);
                CHECK(desk.Ask(1, up, StartTime).go);
                CHECK(!desk.Ask(2, up, StartTime).go);
                desk.Climber(1, up ? gap : Top - gap, up ? speed : -speed);
                desk.Tell(StartTime + 0.1f);
                CHECK(desk.Ask(1, up, StartTime + 0.1f).go);
                // It holds still on its turn, or comes back on it.
                CHECK(desk.Ask(2, up, StartTime + 0.1f).go == (gap == 100.0f && speed >= 0.0f));
            }
        }
    }

    // A person is followed only while it climbs, and expected to stand as long
    // again as it has.
    {
        Desk desk;
        Member &person = desk.Climber(1, 120.0f, 200.0f);
        desk.Tell(StartTime);
        CHECK(desk.Ask(2, true, StartTime).go);
        CHECK(!desk.Ask(3, false, StartTime).go);
        desk.crowd.live.ladders.Clear();
        person.state.velocity.z = 0.0f;
        desk.Tell(StartTime + 1.0f);
        CHECK(!desk.Ask(2, true, StartTime + 1.0f).go);
        CHECK(desk.Ask(2, true, StartTime + 1.0f).freeIn == 1.0f);
        desk.Tell(StartTime + 9.0f);
        CHECK(desk.Ask(2, true, StartTime + 9.0f).freeIn == 8.0f);
        person.state.velocity.z = -200.0f;
        desk.Tell(StartTime + 9.0f);
        CHECK(std::fabs(desk.Ask(2, true, StartTime + 9.0f).freeIn - 0.6f) < 0.001f);
    }

    // A turn that is not used within two seconds goes to the next, and its bot to
    // the end of the line; with nobody else there it keeps it.
    {
        Desk desk;
        const auto both = [&desk](float time) {
            const bool first = desk.Ask(1, true, time).go;
            const bool second = desk.Ask(2, false, time).go;
            return (first ? 1 : 0) + (second ? 2 : 0);
        };
        CHECK(both(StartTime) == 1);
        for (const float after : { 0.4f, 0.8f, 1.2f, 1.6f, 1.99f }) {
            CHECK(both(StartTime + after) == 1);
        }

        CHECK(both(StartTime + 2.01f) == 2);
        CHECK(both(StartTime + 2.4f) == 2);
        desk.crowd.live.ladders.Release(2);
        CHECK(desk.Ask(1, true, StartTime + 2.5f).go);
        for (float after = 2.9f; after < 9.0f; after += 0.4f) {
            CHECK(desk.Ask(1, true, StartTime + after).go);
        }
    }

    // One that is on the ladder has as long as it likes.
    {
        Desk desk;
        CHECK(desk.Ask(1, true, StartTime).go);
        desk.Climber(1, 50.0f);
        for (float after = 0.4f; after < 9.0f; after += 0.4f) {
            desk.Tell(StartTime + after);
            CHECK(desk.Ask(1, true, StartTime + after).go);
            CHECK(!desk.Ask(2, false, StartTime + after).go);
        }
    }

    // One that got off again, as at a floor half way up, and stays away goes to the
    // end of the line like one that never got on, and may get on again later.
    {
        Desk desk;
        CHECK(desk.Ask(1, true, StartTime).go);
        Member &climber = desk.Climber(1, 50.0f);
        desk.Tell(StartTime + 0.4f);
        CHECK(desk.Ask(1, true, StartTime + 0.4f).go);
        climber.onLadder = false;
        for (float after = 0.8f; after < 2.4f; after += 0.4f) {
            desk.Tell(StartTime + after);
            CHECK(desk.Ask(1, true, StartTime + after).go);
            CHECK(!desk.Ask(2, false, StartTime + after).go);
        }

        desk.Tell(StartTime + 2.41f);
        CHECK(!desk.Ask(1, true, StartTime + 2.41f).go);
        CHECK(desk.Ask(2, false, StartTime + 2.41f).go);
        desk.crowd.live.ladders.Release(2);
        CHECK(desk.Ask(1, true, StartTime + 2.5f).go);
        // It has yet to get on: nobody follows it.
        CHECK(!desk.crowd.live.ladders.All()[0].mounted);
        CHECK(!desk.Ask(3, true, StartTime + 2.5f).go);
    }

    // A turn nobody asks for is over after half a second, and so is one from
    // before the clock went back.
    for (const float later : { 0.4f, 0.6f, -1.0f }) {
        Desk desk;
        CHECK(desk.Ask(1, true, StartTime).go);
        CHECK(desk.Ask(2, false, StartTime + later).go == (later != 0.4f));
    }

    // An entity has one turn; other teams and other ladders have their own.
    {
        Desk desk;
        CHECK(desk.Ask(1, true, StartTime).go && desk.Ask(2, false, StartTime, Theirs).go);
        CHECK(desk.Ask(3, false, StartTime, Ours, 1).go);
        CHECK(!desk.Ask(4, false, StartTime).go);
        CHECK(desk.Ask(1, true, StartTime, Ours, 2).go);
        CHECK(desk.Ask(4, false, StartTime).go);
        CHECK(desk.crowd.live.ladders.All().size() == 4);
    }

    // One that hangs on the ladder when it asks does not wait there; one that
    // stands at its foot does.
    for (const bool hangs : { true, false }) {
        Desk desk;
        desk.Climber(1, 0.0f).state.onGround = !hangs;
        desk.Tell(StartTime);
        CHECK(!desk.Ask(2, false, StartTime - 0.1f).go);
        CHECK(desk.Ask(1, true, StartTime).go == hangs);
    }

    // No more turns than a server has players.
    {
        Desk desk;
        for (int entity = 1; entity <= 100; entity++) {
            CHECK(desk.Ask(entity, true, StartTime).go == (entity == 1));
        }

        CHECK(desk.crowd.live.ladders.All().size() == 32);
    }
}

// An enemy on the ladder changes no reply.
void TestEnemiesIgnored() {
    for (const float speed : { 0.0f, -200.0f }) {
        Desk desk;
        desk.Climber(1, 60.0f, speed, Theirs);
        desk.Tell(StartTime);
        CHECK(desk.Ask(2, true, StartTime).go);
        const LadderReply reply = desk.Ask(3, false, StartTime);
        CHECK(!reply.go && reply.freeIn == 1.0f);
    }

    // Nor what a route does, until the two stand face to face.
    std::vector<float> heights;
    for (const bool enemy : { true, false }) {
        Crowd crowd;
        Member &bot = crowd.AddBot(1, Vec3(100.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        if (enemy) {
            crowd.AddClimber(2, Top - 10.0f, Theirs);
        }

        crowd.Run(0.6f);
        CHECK(bot.Hangs());
        heights.push_back(bot.Feet().z);
    }

    CHECK(heights[0] == heights[1]);
}

// Bots that come from both ends at once all get there, and never meet.
void TestBothEnds() {
    for (const int each : { 1, 3 }) {
        const float limit = each == 1 ? 10.0f : 60.0f;
        Crowd crowd;
        for (int index = 0; index < each; index++) {
            const float aside = 60.0f * static_cast<float>(index - each / 2);
            crowd.AddBot(2 * index + 1, Vec3(60.0f, aside, 0.0f), Vec3(440.0f, 100.0f - aside, Top));
            crowd.AddBot(2 * index + 2, Vec3(310.0f, aside, Top), Vec3(-100.0f, 300.0f + aside, 0.0f));
        }

        const auto arrived = [&crowd]() {
            return std::all_of(crowd.members.begin(), crowd.members.end(),
                [](const std::unique_ptr<Member> &member) { return member->At(member->goal); });
        };
        bool met = false;
        bool waited = false;
        while (crowd.time < StartTime + limit && !arrived()) {
            crowd.Frame();
            met = met || crowd.Meets();
            for (const std::unique_ptr<Member> &member : crowd.members) {
                waited = waited || member->output.waits;
            }
        }

        CHECK(arrived());
        CHECK(!met);
        CHECK(waited);
        for (const std::unique_ptr<Member> &member : crowd.members) {
            CHECK(member->events.size() == 1 && member->Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
        }
    }

    // Without turns they do meet, so the checks above mean something.
    Crowd crowd;
    crowd.AddBot(1, Vec3(60.0f, 0.0f, 0.0f), Vec3(440.0f, 0.0f, Top)).flags = 0;
    crowd.AddBot(2, Vec3(310.0f, 0.0f, Top), Vec3(-100.0f, 300.0f, 0.0f)).flags = 0;
    bool met = false;
    while (crowd.time < StartTime + 5.0f) {
        crowd.Frame();
        met = met || crowd.Meets();
    }

    CHECK(met);
}

// Whether an event tells of the way up the ladder, whichever way its bot went.
bool IsWayUp(const bb_route_event &event) {
    return std::fabs(event.from.z) < 1.0f && std::fabs(event.to.z - Top) < 1.0f;
}

// How far a bot has to walk to the ladder's takeoff, by its route.
float WayLeft(const Member &bot) {
    const std::vector<NavWaypoint> &points = bot.route.Points();
    Vec3 last = bot.input.feet;
    float left = 0.0f;
    for (std::size_t index = bot.route.Next(); index < points.size(); index++) {
        if (points[index].move == NavMove::Ladder) {
            return index == bot.route.Next() ? Length(points[index - 1].point - last) : left;
        }

        left += Length(points[index].point - last);
        last = points[index].point;
    }

    return std::numeric_limits<float>::infinity();
}

// A person stands on the only ladder for good. A bot comes no nearer than where
// people wait, stands there until it has waited ten seconds, goes without the
// ladder for twenty and then asks again. So it does when its goal is gone every
// second for a moment.
void TestCampedLadder() {
    constexpr float MaxWait = 10.0f;
    constexpr float Slack = 0.1f;
    constexpr float NearestWait = 72.0f;
    constexpr float Closed = 20.0f;
    // A wall with its end 60 units before the takeoff.
    const TestBox corner { 60.0f, 30.0f, 140.0f, 60.0f, RoomHeight };
    for (const bool hasCorner : { false, true }) {
        for (const bool forgets : { false, true }) {
            Crowd crowd(hasCorner ? std::vector<TestBox> { Platform, corner } : std::vector<TestBox> { Platform });
            crowd.AddClimber(9, 80.0f);
            const Vec3 start = hasCorner ? Vec3(80.0f, 280.0f, 0.0f) : Vec3(-120.0f, 0.0f, 0.0f);
            Member &bot = crowd.AddBot(1, start, Vec3(300.0f, 0.0f, Top));
            float waitsSince = 0.0f;
            float nextGap = StartTime + 1.0f;
            bool steady = true;
            float nearest = std::numeric_limits<float>::infinity();
            while (crowd.time < StartTime + 20.0f && bot.events.empty()) {
                bot.hasGoal = !forgets || crowd.time < nextGap;
                nextGap += bot.hasGoal ? 0.0f : 1.0f;
                crowd.Frame();
                if (!bot.hasGoal || !bot.events.empty()) {
                    continue;
                }

                nearest = std::min(nearest, WayLeft(bot));
                if (bot.output.waits && waitsSince == 0.0f) {
                    waitsSince = bot.input.time;
                }

                steady = steady && (waitsSince == 0.0f || bot.output.waits);
                CHECK(!bot.output.waits || (bot.output.steering && bot.output.hasPath));
                CHECK(!bot.output.waits || bot.output.remaining > Top);
            }

            CHECK(steady && waitsSince > 0.0f);
            CHECK(nearest >= NearestWait);
            CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED) == 1);
            const float waited = bot.input.time - waitsSince;
            CHECK(waited > MaxWait - Slack && waited < MaxWait + Slack);
            CHECK(!bot.events.empty() && bot.events[0].seconds >= MaxWait && bot.events[0].seconds < MaxWait + Slack);
            CHECK(!bot.events.empty() && IsWayUp(bot.events[0]));
            CHECK(crowd.live.ladders.All().empty());

            // Nothing leads there for a while; the host leads it meanwhile.
            bot.hasGoal = true;
            const float gaveUp = bot.input.time;
            while (crowd.time < gaveUp + 2.0f * Closed && !bot.output.hasPath) {
                crowd.Frame();
            }

            CHECK(bot.input.time > gaveUp + Closed - Slack && bot.input.time < gaveUp + Closed + 1.0f + Slack);
            crowd.Run(MaxWait - 1.0f);
            CHECK(bot.output.waits && bot.events.size() == 1);
            crowd.Run(2.0f);
            CHECK(bot.events.size() == 2);
        }
    }
}

// Where the ladder ahead becomes free the waiting bot climbs it.
void TestWaitEnds() {
    Crowd crowd;
    Member &person = crowd.AddClimber(9, 80.0f);
    Member &bot = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
    crowd.Run(4.0f);
    CHECK(bot.output.waits && bot.output.moveSpeed == 0.0f);
    CHECK(Length(bot.output.goal - bot.input.feet) <= 24.0f);
    person.climbs = -200.0f;
    crowd.Run(1.0f);
    CHECK(bot.output.waits);
    person.alive = false;
    crowd.Run(3.0f);
    CHECK(bot.At(bot.goal) && bot.events.size() == 1);
}

// Two ladders lead up side by side with a person on each. The bot goes to the
// second one when the first is taken, and waits there; it gives up each after ten
// seconds and does not run to and fro between them.
void TestTwoCampedLadders() {
    constexpr float MaxWait = 10.0f;
    constexpr float Slack = 0.1f;
    constexpr float South = -170.0f;
    TestBrush second = WestLadder;
    second.lo[1] = South - 16.0f;
    second.hi[1] = South + 16.0f;
    for (const float stood : { 0.0f, 30.0f }) {
        Crowd crowd({ Platform }, { WestLadder, second });
        crowd.AddClimber(8, 80.0f);
        crowd.AddClimber(9, 80.0f).state.origin.y = South;
        crowd.time -= stood;
        crowd.Tell();
        crowd.time = StartTime;
        Member &bot = crowd.AddBot(1, Vec3(-100.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        float longest = 0.0f;
        float waitsSince = -1.0f;
        int turnedRound = 0;
        bool waitedAtOne = false;
        bool south = false;
        while (crowd.time < StartTime + 29.0f) {
            crowd.Frame();
            if (!bot.output.waits) {
                waitsSince = -1.0f;
                continue;
            }

            waitsSince = waitsSince < 0.0f ? bot.input.time : waitsSince;
            longest = std::max(longest, bot.input.time - waitsSince);
            const std::vector<NavWaypoint> &points = bot.route.Points();
            const auto climb = std::find_if(points.begin(), points.end(),
                [](const NavWaypoint &point) { return point.move == NavMove::Ladder; });
            const bool nowSouth = climb != points.end() && climb->point.y < South * 0.5f;
            turnedRound += waitedAtOne && nowSouth != south ? 1 : 0;
            waitedAtOne = true;
            south = nowSouth;
        }

        // Once as it finds the first one taken, and once when it gives that up.
        CHECK(turnedRound == 2);
        CHECK(longest < MaxWait + Slack);
        CHECK(bot.events.size() == 2 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED) == 2);
        for (const bb_route_event &event : bot.events) {
            CHECK(event.seconds >= MaxWait && event.seconds < MaxWait + Slack);
        }

        // The two are not the same one.
        CHECK(bot.events.size() == 2 && std::fabs(bot.events[0].from.y - bot.events[1].from.y) > 100.0f);
    }
}

// A person camps on the ladder, and there is another one round some walls. A bot
// that finds it takes that way as soon as it is quicker, and keeps to it.
void TestOtherWay() {
    // A wall between the two feet with a gap at its far end; the slower the
    // players, the longer the other way takes them.
    const TestBrush southLadder { { 434.0f, -104.0f, 0.0f }, { 466.0f, -100.0f, Top }, "func_ladder", "" };
    const TestBox small { PlatformWest, -100.0f, 500.0f, 200.0f, Top };
    const TestBox wall { 240.0f, -440.0f, 250.0f, -100.0f, RoomHeight };
    struct Case {
        bool hasWall;
        float maxSpeed;
        // How much longer the other way takes, at least and at most.
        float least;
        float most;
        float stood;
    };
    const Case cases[] = {
        { false, 125.0f, 4.0f, 6.0f, 3.0f },
        { true, 125.0f, 7.0f, 9.0f, 30.0f },
        { true, 80.0f, 11.0f, 13.5f, 30.0f },
        { true, 50.0f, 18.0f, 22.0f, 30.0f },
    };
    for (const Case &test : cases) {
        Crowd crowd(test.hasWall ? std::vector<TestBox> { small, wall } : std::vector<TestBox> { small },
            { WestLadder, southLadder });
        crowd.params.maxSpeed = test.maxSpeed;
        // Else the slowest do not get going.
        crowd.params.stopSpeed = 10.0f;
        const Vec3 start(60.0f, 0.0f, 0.0f);
        const Vec3 goal(240.0f, 0.0f, Top);
        const NavAbility ability = NavAbility::From(crowd.params);
        const auto seconds = [&](bool closed) {
            NavQuery query;
            for (std::size_t area = 0; area < crowd.graph.Areas().size(); area++) {
                const std::vector<NavLink> &links = crowd.graph.Areas()[area].links;
                for (std::size_t index = 0; closed && index < links.size(); index++) {
                    if (links[index].move == NavMove::Ladder && links[index].record == 0) {
                        AddDelay(query.delays, { static_cast<int>(area), static_cast<int>(index) },
                            std::numeric_limits<float>::infinity());
                    }
                }
            }

            std::vector<NavStep> path;
            CHECK(crowd.graph.FindPath(start, goal, ability, path, query));
            std::vector<NavWaypoint> points;
            NavGraph::Smooth(start, goal, path, points);
            float total = 0.0f;
            for (std::size_t index = 1; index < points.size(); index++) {
                const bool climbs = points[index].move == NavMove::Ladder;
                total += climbs ? 1.0f : Length(points[index].point - points[index - 1].point) / ability.walkSpeed;
            }

            return total;
        };
        const float longer = seconds(true) - seconds(false);
        CHECK(longer >= test.least && longer <= test.most);

        crowd.AddClimber(9, 80.0f);
        crowd.time -= test.stood;
        crowd.Tell();
        crowd.time = StartTime;
        Member &bot = crowd.AddBot(1, start, goal);
        bool south = false;
        int turnedRound = 0;
        float waitsSince = 0.0f;
        float leftAfter = 0.0f;
        while (crowd.time < StartTime + 90.0f && !bot.At(goal)) {
            crowd.Frame();
            if (bot.output.waits && waitsSince == 0.0f) {
                waitsSince = bot.input.time;
            }

            for (const NavWaypoint &point : bot.route.Points()) {
                if (point.move == NavMove::Ladder) {
                    const bool nowSouth = point.point.x > 300.0f;
                    leftAfter = nowSouth && !south && turnedRound == 0 ? bot.input.time - waitsSince : leftAfter;
                    turnedRound += nowSouth != south ? 1 : 0;
                    south = nowSouth;
                }
            }
        }

        CHECK(bot.At(goal));
        CHECK(south && turnedRound == 1);
        constexpr float LongestWait = 5.0f;
        CHECK(leftAfter < LongestWait);
        CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
    }
}

// Leads a bot up the ladder until its feet are this high.
Member &ClimbTo(Crowd &crowd, float height) {
    Member &bot = crowd.AddBot(1, Vec3(100.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
    while (crowd.time < StartTime + 5.0f && bot.Feet().z < height) {
        crowd.Frame();
    }

    CHECK(bot.Hangs() && bot.output.steering);
    return bot;
}

// In nine of ten climbs people never turned up or down faster than this on a ladder,
// and to the sides faster than 731 degrees a second.
constexpr float MostPitchRate = 354.0f;
constexpr float MostYawRate = 600.0f;

// A bot that has to turn back on a ladder goes on looking the way it looked, up at the
// ladder or down away from it, and level at the end: it presses back.
void TestLooksOnTurningBack() {
    constexpr float MostClimbSeconds = 4.0f;
    // It waits for one that is in its way for 2 s first.
    constexpr float MostSeconds = 6.0f;
    constexpr float Middle = Top * 0.5f;
    constexpr float Apart = 80.0f;
    constexpr float Slack = 1.0f;
    constexpr float MostTurn = 45.0f;
    constexpr float FullTurn = 360.0f;
    for (const bool up : { true, false }) {
        Crowd crowd;
        Member &bot = up ? crowd.AddBot(1, Vec3(100.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top))
                         : crowd.AddBot(1, Vec3(280.0f, 0.0f, Top), Vec3(100.0f, 0.0f, 0.0f));
        const float end = crowd.time + MostClimbSeconds;
        while (crowd.time < end && !(bot.Hangs() && (bot.Feet().z >= Middle) == up)) {
            crowd.Frame();
        }

        CHECK(bot.Hangs());
        crowd.AddClimber(9, bot.Feet().z + (up ? Apart : -Apart));
        // How far it looked the other way, up or down, and turned to a side.
        float other = 0.0f;
        float turned = 0.0f;
        const float yaw = bot.view.yaw;
        const float met = crowd.time;
        while (crowd.time < met + MostSeconds && bot.events.empty()) {
            crowd.Frame();
            if (bot.Hangs()) {
                other = std::max(other, up ? bot.view.pitch : -bot.view.pitch);
                turned = std::max(turned, std::fabs(std::remainder(bot.view.yaw - yaw, FullTurn)));
            }
        }

        CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TURNED_BACK) == 1);
        CHECK(other <= Slack);
        CHECK(turned <= MostTurn);
        CHECK(bot.view.fastestPitch > 0.0f && bot.view.fastestPitch <= MostPitchRate);
        CHECK(bot.view.fastestYaw <= MostYawRate);
    }
}

// A person gets on against a bot half way up: it makes way at once. One that
// stops above it is waited for a while.
void TestMeetsPerson() {
    constexpr float HoldSeconds = 2.0f;
    for (const bool stops : { false, true }) {
        for (const bool hasGoal : { true, false }) {
            Crowd crowd;
            Member &bot = ClimbTo(crowd, 60.0f);
            Member &person = crowd.AddClimber(9, 150.0f);
            person.climbs = stops ? 0.0f : -200.0f;
            // A fight takes its goal away: it makes way all the same.
            bot.hasGoal = hasGoal;
            const float met = crowd.time;
            float held = 0.0f;
            float highest = 0.0f;
            while (crowd.time < met + 6.0f && bot.events.empty()) {
                crowd.Frame();
                held += bot.output.steering && bot.output.moveSpeed == 0.0f ? crowd.params.frameSeconds : 0.0f;
                highest = std::max(highest, bot.Feet().z);
            }

            CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TURNED_BACK) == 1);
            CHECK(!bot.events.empty() && IsWayUp(bot.events[0]));
            CHECK(bot.state.onGround && bot.Feet().z < 1.0f);
            CHECK(bot.input.time - met < 3.0f + (stops ? HoldSeconds : 0.0f));
            CHECK(stops ? std::fabs(held - HoldSeconds) < 0.1f : held < 0.1f);
            CHECK(!stops || (highest > 60.0f && highest < 150.0f - 72.0f));
            CHECK(crowd.live.blocks.All().empty());
            // The ladder is left alone for a while.
            bot.hasGoal = true;
            person.alive = false;
            crowd.Run(1.1f);
            CHECK(crowd.live.ladders.All().empty());
            crowd.Run(1.9f);
            CHECK(!bot.output.hasPath && bot.events.size() == 1);
        }
    }

    // One that climbs on ahead is followed, not left.
    Crowd crowd;
    Member &bot = ClimbTo(crowd, 20.0f);
    Member &person = crowd.AddClimber(9, 100.0f);
    person.climbs = 40.0f;
    while (crowd.time < StartTime + 10.0f && person.Feet().z < Top - 2.0f) {
        crowd.Frame();
        CHECK(person.Feet().z - bot.Feet().z > 72.0f);
    }

    person.alive = false;
    crowd.Run(2.0f);
    CHECK(bot.At(bot.goal) && bot.events.size() == 1);
}

// The ladder with a floor half way up it, and a hole in that for climbers. The
// floor is of an entity, so there is room under it.
constexpr float HalfWay = 100.0f;

std::vector<TestBrush> LadderThroughFloor() {
    constexpr float Thickness = 16.0f;
    const auto floor = [&](float west, float south, float east, float north) {
        return TestBrush { { west, south, HalfWay - Thickness }, { east, north, HalfWay }, "func_wall", "" };
    };
    return { WestLadder, floor(60.0f, -200.0f, 158.0f, 200.0f), floor(158.0f, 17.0f, 196.0f, 200.0f),
        floor(158.0f, -200.0f, 196.0f, -17.0f) };
}

// A bot gets off half way up, is to go on up the same ladder and is kept busy
// beside it: one that wants to come down does not wait for it in vain.
void TestBusyHalfWay() {
    constexpr float MostSeconds = 4.0f;
    Crowd crowd({ Platform }, LadderThroughFloor());
    Member &busy = crowd.AddBot(1, Vec3(60.0f, 0.0f, 0.0f), Vec3(170.0f, -150.0f, HalfWay));
    while (crowd.time < StartTime + MostSeconds && busy.events.empty()) {
        crowd.Frame();
    }

    CHECK(busy.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
    busy.goal = Vec3(300.0f, 0.0f, Top);
    busy.flags |= BB_MOVEMENT_BUSY;
    crowd.Place(busy, Vec3(110.0f, -90.0f, HalfWay));
    Member &other = crowd.AddBot(2, Vec3(400.0f, 60.0f, Top), Vec3(-100.0f, 300.0f, 0.0f));
    const float began = crowd.time;
    while (crowd.time < began + MostSeconds && other.events.empty()) {
        crowd.Tell();
        crowd.Update(busy);
        crowd.Update(other);
        crowd.Move(other);
        crowd.time += crowd.params.frameSeconds;
    }

    CHECK(busy.events.size() == 1);
    CHECK(other.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
}

// One that gets off half way up is not held back by a person that stands on the
// ladder more than a body above that floor, but by one that is nearer.
void TestPersonAboveFloor() {
    constexpr float MostSeconds = 8.0f;
    constexpr float LadderTop = 200.0f;
    std::vector<TestBrush> brushes = LadderThroughFloor();
    brushes[0].hi[2] = LadderTop;
    // The person leaves 4 units above the floor, less than a climber takes in longer
    // frames, and one that would run into somebody does not move at all.
    constexpr float ShortFrame = 0.01f;
    for (const float above : { 76.0f, 60.0f }) {
        Crowd crowd({ Platform }, brushes);
        crowd.params.frameSeconds = ShortFrame;
        Member &bot = crowd.AddBot(1, Vec3(100.0f, 0.0f, 0.0f), Vec3(170.0f, -150.0f, HalfWay));
        while (crowd.time < StartTime + MostSeconds && !bot.Hangs()) {
            crowd.Frame();
        }

        crowd.AddClimber(9, HalfWay + above);
        crowd.Tell();
        CHECK(crowd.live.ladders.Players().size() == 2);
        bool held = false;
        while (crowd.time < StartTime + MostSeconds && bot.events.empty()) {
            crowd.Frame();
            held = held || (bot.Hangs() && bot.output.steering && bot.output.moveSpeed == 0.0f);
        }

        const bool clear = above > 72.0f;
        CHECK(held == !clear);
        CHECK((bot.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1) == clear);
        CHECK((bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TURNED_BACK) == 1) == !clear);
    }
}

// Off the ladder at a floor half way up the route first leads the bot out of the
// ladder's reach, also while it is a little above the ground there, but not once it
// has fallen to the foot.
void TestLeavesAboveGround() {
    constexpr float MostSeconds = 4.0f;
    constexpr float Hop = 10.0f;
    constexpr float Fall = -HalfWay;
    Crowd crowd({ Platform }, LadderThroughFloor());
    Member &bot = crowd.AddBot(1, Vec3(60.0f, 0.0f, 0.0f), Vec3(170.0f, 150.0f, HalfWay));
    while (crowd.time < StartTime + MostSeconds && bot.events.empty()) {
        crowd.Frame();
    }

    CHECK(bot.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
    crowd.Tell();
    const auto lead = [&crowd, &bot](float height) {
        Route route = bot.route;
        RouteInput input = bot.input;
        input.feet = bot.Feet() + Vec3(0.0f, 0.0f, height);
        input.onGround = height == 0.0f;
        input.time = crowd.time;
        RouteOutput output;
        route.Update(crowd.graph, input, output, &crowd.map, &crowd.live);
        CHECK(output.steering && output.walks);
        return output;
    };
    const RouteOutput stands = lead(0.0f);
    CHECK(stands.moveYaw != stands.pathYaw);
    CHECK(lead(Hop).moveYaw == stands.moveYaw);
    const RouteOutput falls = lead(Fall);
    CHECK(falls.moveYaw == falls.pathYaw);
}

// A ladder that goes on past a floor half way up, of the world or an entity: the
// way on from there leads past the ladder's hole, and a bot that comes down or up
// does not fall back into that, nor stand beside it.
void TestFloorHalfWay() {
    constexpr float Floor = 100.0f;
    constexpr float Thickness = 16.0f;
    constexpr float MostSeconds = 4.0f;
    constexpr float MostTouchSeconds = 0.3f;
    struct Case {
        bool ofWorld;
        Vec3 start;
        // Where a second one starts, that follows the first.
        Vec3 next;
    };
    const Case cases[] = {
        { true, Vec3(300.0f, 0.0f, Top), Vec3(400.0f, 60.0f, Top) },
        { false, Vec3(300.0f, 0.0f, Top), Vec3(400.0f, 60.0f, Top) },
        { false, Vec3(60.0f, 0.0f, 0.0f), Vec3(80.0f, 60.0f, 0.0f) },
    };
    const Vec3 goals[] = { Vec3(170.0f, -150.0f, Floor), Vec3(170.0f, 150.0f, Floor), Vec3(100.0f, -150.0f, Floor),
        Vec3(100.0f, 150.0f, Floor) };
    for (const Case &way : cases) {
        for (std::size_t index = 0; index < 2 * std::size(goals); index++) {
            const Vec3 goal = goals[index % std::size(goals)];
            const bool alone = index >= std::size(goals);
            std::vector<TestBox> boxes = { Platform };
            std::vector<TestBrush> brushes = { WestLadder };
            const auto addFloor = [&](float west, float south, float east, float north) {
                if (way.ofWorld) {
                    boxes.push_back({ west, south, east, north, Floor });
                } else {
                    brushes.push_back({ { west, south, Floor - Thickness }, { east, north, Floor }, "func_wall", "" });
                }
            };
            addFloor(60.0f, -200.0f, 158.0f, 200.0f);
            addFloor(158.0f, 17.0f, 196.0f, 200.0f);
            addFloor(158.0f, -200.0f, 196.0f, -17.0f);
            Crowd crowd(boxes, brushes);
            crowd.AddBot(1, way.start, goal);
            if (!alone) {
                crowd.AddBot(2, way.next, Vec3(goal.x, -goal.y, Floor));
            }

            float lowest = Floor;
            // How long the two still touch the ladder once they are off it.
            float touches = 0.0f;
            while (crowd.time < StartTime + 2.0f * MostSeconds) {
                crowd.Frame();
                for (const std::unique_ptr<Member> &member : crowd.members) {
                    lowest = member->events.empty() ? lowest : std::min(lowest, member->Feet().z);
                    touches += !member->events.empty() && member->onLadder ? crowd.params.frameSeconds : 0.0f;
                }

                CHECK(crowd.time < StartTime + MostSeconds || crowd.members[0]->At(crowd.members[0]->goal));
            }

            CHECK(lowest > Floor - 1.0f);
            CHECK(touches < 2.0f * MostTouchSeconds);
            for (const std::unique_ptr<Member> &member : crowd.members) {
                CHECK(member->At(member->goal));
                CHECK(member->events.size() == 1);
                CHECK(member->Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1);
            }
        }
    }
}

// A drop beside the ladder is the climb out of turn, as who falls there catches
// the ladder: with turns nobody takes it, and nobody meets anybody, nor in the
// doorway before the ladder, where two do not pass each other.
void TestDropsBesideLadder() {
    constexpr float SafeFallSpeed = 580.0f;
    constexpr float MostSeconds = 12.0f;
    constexpr float WallHeight = 250.0f;
    // Walls leave no other edge to drop from.
    const std::vector<TestBox> boxes = { Platform, { 180.0f, 24.0f, 232.0f, 200.0f, WallHeight },
        { 180.0f, -200.0f, 232.0f, -24.0f, WallHeight }, { 180.0f, 200.0f, 540.0f, 240.0f, WallHeight },
        { 180.0f, -240.0f, 540.0f, -200.0f, WallHeight }, { 500.0f, -200.0f, 540.0f, 200.0f, WallHeight } };
    for (const bool turns : { true, false }) {
        Crowd crowd(boxes);
        crowd.params.maxSafeFallSpeed = SafeFallSpeed;
        crowd.AddBot(1, Vec3(100.0f, 0.0f, 0.0f), Vec3(400.0f, 60.0f, Top));
        crowd.AddBot(2, Vec3(300.0f, 0.0f, Top), Vec3(80.0f, 100.0f, 0.0f));
        crowd.AddBot(3, Vec3(350.0f, 0.0f, Top), Vec3(80.0f, -100.0f, 0.0f));
        for (const std::unique_ptr<Member> &member : crowd.members) {
            member->flags = turns ? BB_MOVEMENT_LADDER_TURNS : 0u;
        }

        bool drops = false;
        while (crowd.time < StartTime + MostSeconds) {
            crowd.Frame();
            CHECK(!turns || !crowd.Meets());
            for (const std::unique_ptr<Member> &member : crowd.members) {
                const std::vector<NavWaypoint> &points = member->route.Points();
                drops = drops || std::any_of(points.begin(), points.end(), [](const NavWaypoint &point) {
                    return point.move == NavMove::Drop;
                });
            }
        }

        // Without turns it is a way like others.
        CHECK(drops != turns);
        for (const std::unique_ptr<Member> &member : crowd.members) {
            CHECK(!turns || (member->At(member->goal) && member->events.size() == 1));
        }
    }
}

// With its turn a bot goes round a corner before the ladder: against the wall
// beside it one as slow as a ducked player hardly moves.
void TestCornerBeforeLadder() {
    constexpr float DuckedSpeed = 83.0f;
    constexpr float MostSeconds = 4.0f;
    constexpr float WallHeight = 250.0f;
    const std::vector<TestBox> boxes = { Platform, { 100.0f, 28.0f, 200.0f, 200.0f, WallHeight },
        { 100.0f, -200.0f, 200.0f, -28.0f, WallHeight } };
    for (const float startY : { -90.0f, -40.0f, 40.0f, 90.0f }) {
        Crowd crowd(boxes);
        crowd.params.maxSpeed = DuckedSpeed;
        Member &bot = crowd.AddBot(1, Vec3(80.0f, startY, 0.0f), Vec3(400.0f, 0.0f, Top));
        while (crowd.time < StartTime + MostSeconds && !bot.Hangs()) {
            crowd.Frame();
        }

        CHECK(bot.Hangs());
    }
}

// When turns stop while a bot holds behind a person, it climbs on.
void TestTurnsStopWhileHolding() {
    constexpr float HoldsWithin = 2.0f;
    constexpr float ClimbsWithin = 3.0f;
    Crowd crowd;
    Member &bot = ClimbTo(crowd, 20.0f);
    Member &person = crowd.AddClimber(9, bot.Feet().z + 80.0f);
    const float met = crowd.time;
    while (crowd.time < met + HoldsWithin && bot.output.moveSpeed != 0.0f) {
        crowd.Frame();
    }

    CHECK(bot.Hangs() && bot.output.steering && bot.output.moveSpeed == 0.0f);
    bot.flags = 0;
    person.alive = false;
    crowd.Run(ClimbsWithin);
    CHECK(bot.Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1 && bot.events.size() == 1);
}

// One that only stands beside the ladder touches it on and off: it is waited for
// no longer than one that hangs there.
void TestTouchesOnAndOff() {
    constexpr float HoldSeconds = 2.0f;
    constexpr int Period = 10;
    Crowd crowd;
    Member &bot = ClimbTo(crowd, 60.0f);
    Member &person = crowd.AddClimber(9, 135.0f);
    const float met = crowd.time;
    for (int frame = 1; crowd.time < met + 6.0f && bot.events.empty(); frame++) {
        person.onLadder = frame % Period != 0;
        crowd.Frame();
    }

    CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TURNED_BACK) == 1);
    CHECK(crowd.time - met < 1.5f + HoldSeconds);
}

// People above and below that never move: the bot tries both ways and then lets
// go of the ladder.
void TestHeldFromBothSides() {
    constexpr float MostSeconds = 16.1f;
    for (const bool hasGoal : { true, false }) {
        Crowd crowd;
        Member &bot = ClimbTo(crowd, 74.0f);
        const float began = crowd.time;
        crowd.AddClimber(8, bot.Feet().z - 74.0f);
        crowd.AddClimber(9, bot.Feet().z + 74.0f);
        bot.hasGoal = hasGoal;
        while (crowd.time < began + MostSeconds && bot.events.empty()) {
            crowd.Frame();
        }

        CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_JUMPED_OFF) == 1);
        CHECK(!bot.onLadder && bot.output.jump && bot.output.steering && bot.output.aims);
        // Nor does its view turn faster then than people's on ladders.
        CHECK(bot.view.fastestPitch > 0.0f && bot.view.fastestPitch <= MostPitchRate);
        CHECK(bot.view.fastestYaw <= MostYawRate);
        crowd.Run(1.0f);
        CHECK(bot.state.onGround && bot.Feet().z < 1.0f && bot.Feet().x < ClimberX - 40.0f);
        CHECK(crowd.live.ladders.All().empty());
    }
}

// Alone on a ladder it does not get up, a bot climbs back; that is no meeting.
void TestStuckAlone() {
    constexpr float MostSeconds = 17.0f;
    Crowd crowd;
    Member &bot = ClimbTo(crowd, 60.0f);
    bot.flags |= BB_MOVEMENT_SHARES_BLOCKS;
    // An enemy is in the way, who is none of the team's business.
    crowd.AddClimber(9, bot.Feet().z + 74.0f, Theirs);
    const float began = crowd.time;
    while (crowd.time < began + MostSeconds && bot.events.empty()) {
        crowd.Frame();
    }

    CHECK(bot.events.size() == 1 && bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_TIME) == 1);
    CHECK(bot.events.empty() || (bot.events[0].seconds > 8.0f && bot.events[0].seconds < 10.0f));
    CHECK(bot.state.onGround && bot.Feet().z < 1.0f);
    CHECK(crowd.live.blocks.All().size() == 1);
}

// A bot that dies, starts afresh, is sent elsewhere or is destroyed gives its
// turn back.
void TestTurnGivenBack() {
    enum class Cause {
        Death,
        Round,
        Goal,
        NoGoal,
        Switch,
    };
    for (const Cause cause : { Cause::Death, Cause::Round, Cause::Goal, Cause::NoGoal, Cause::Switch }) {
        Crowd crowd;
        Member &first = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        Member &second = crowd.AddBot(2, Vec3(330.0f, 0.0f, Top), Vec3(-100.0f, 300.0f, 0.0f));
        while (crowd.time < StartTime + 5.0f && !second.output.waits) {
            crowd.Frame();
        }

        CHECK(second.output.waits);
        const float gone = crowd.time;
        switch (cause) {
        case Cause::Death:
            first.alive = false;
            break;
        case Cause::Round:
            crowd.live.NewRound();
            crowd.Place(first, Vec3(-400.0f, 0.0f, 0.0f));
            break;
        case Cause::Goal:
            first.goal = Vec3(-300.0f, 0.0f, 0.0f);
            break;
        case Cause::NoGoal:
            first.hasGoal = false;
            break;
        case Cause::Switch:
            first.flags = 0;
            crowd.Place(first, Vec3(-400.0f, 0.0f, 0.0f));
            break;
        }

        crowd.Frame();
        crowd.Frame();
        CHECK(second.output.waits == (cause == Cause::Death));
        while (crowd.time < gone + 2.0f && second.output.waits) {
            crowd.Frame();
        }

        CHECK(crowd.time - gone < 0.6f);
    }
}

// A bot that fights is not told to wait, from the same update on, but does not
// climb out of turn either; its time to wait runs on.
void TestBusy() {
    Crowd crowd;
    crowd.AddClimber(9, 80.0f);
    Member &bot = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
    while (crowd.time < StartTime + 5.0f && !bot.output.waits) {
        crowd.Frame();
    }

    const float began = bot.input.time;
    crowd.Run(2.0f);
    bot.flags |= BB_MOVEMENT_BUSY;
    crowd.Tell();
    crowd.Update(bot);
    CHECK(!bot.output.waits && !bot.output.steering && bot.output.hasPath);
    bot.flags &= ~static_cast<std::uint32_t>(BB_MOVEMENT_BUSY);
    crowd.Update(bot);
    CHECK(bot.output.waits && bot.output.steering);

    // Pushed to the very foot of the ladder.
    bot.flags |= BB_MOVEMENT_BUSY;
    crowd.Place(bot, Vec3(160.0f, 0.0f, 0.0f));
    crowd.time += crowd.params.frameSeconds;
    while (crowd.time < began + 20.0f && bot.events.empty()) {
        crowd.Tell();
        crowd.Update(bot);
        CHECK(!bot.output.waits && !bot.output.steering);
        crowd.time += crowd.params.frameSeconds;
    }

    CHECK(bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED) == 1);
    CHECK(std::fabs(bot.input.time - began - 10.0f) < 0.1f);
}

// A bot that fights near a ladder nobody else wants does not wait for it. When a
// teammate comes, it has all its time to wait yet, and after the fight it goes to
// the ladder.
void TestBusyAlone() {
    constexpr float MostSeconds = 6.0f;
    for (const float fights : { 4.0f, 15.0f, 30.0f }) {
        for (const bool rival : { true, false }) {
            Crowd crowd;
            Member &bot = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
            bot.flags |= BB_MOVEMENT_BUSY;
            const auto stand = [&crowd, &bot](float seconds) {
                const float end = crowd.time + seconds;
                while (crowd.time < end) {
                    crowd.Tell();
                    crowd.Update(bot);
                    for (std::size_t index = 1; index < crowd.members.size(); index++) {
                        crowd.Update(*crowd.members[index]);
                        crowd.Move(*crowd.members[index]);
                    }

                    CHECK(!bot.output.steering);
                    crowd.time += crowd.params.frameSeconds;
                }
            };
            stand(fights);
            if (rival) {
                crowd.AddBot(2, Vec3(330.0f, 0.0f, Top), Vec3(-100.0f, 300.0f, 0.0f));
                stand(3.0f);
            }

            bot.flags &= ~static_cast<std::uint32_t>(BB_MOVEMENT_BUSY);
            crowd.Frame();
            // While the teammate has the ladder it walks to where people wait.
            CHECK(bot.output.steering || rival);
            crowd.Run(MostSeconds);
            for (const std::unique_ptr<Member> &member : crowd.members) {
                CHECK(member->Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME) == 1 && member->events.size() == 1);
            }
        }
    }
}

// A waiting bot whose goal is gone for a moment keeps its place. Gone for longer,
// it has left the line, and finds a new place from where it is then.
void TestGoalGoneWhileWaiting() {
    constexpr float OtherPlace = 24.0f;
    for (const float gone : { 0.3f, 1.0f }) {
        Crowd crowd;
        crowd.AddClimber(9, 80.0f);
        Member &bot = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        crowd.Run(3.0f);
        CHECK(bot.output.waits);
        const Vec3 place = bot.output.goal;
        // Meanwhile it is pushed aside.
        bot.hasGoal = false;
        crowd.Place(bot, bot.Feet() + Vec3(0.0f, 60.0f, 0.0f));
        crowd.Run(gone);
        bot.hasGoal = true;
        const float back = crowd.time;
        crowd.Frame();
        const bool keeps = gone < 0.5f;
        CHECK(bot.output.waits == keeps);
        while (crowd.time < back + 1.0f && !bot.output.waits) {
            crowd.Frame();
        }

        CHECK(bot.output.waits);
        const float moved = Length2D(bot.output.goal - place);
        CHECK(keeps ? moved == 0.0f : moved > OtherPlace);
    }
}

// Many wait at one end: each comes to a stand, also those that share the last
// place, and none pushes the others.
void TestLongLine() {
    // Before they give up.
    constexpr float Settle = 3.0f;
    constexpr float Watch = 2.0f;
    constexpr int Bots = 4;
    Crowd crowd;
    crowd.AddClimber(9, 80.0f);
    for (int index = 0; index < Bots; index++) {
        crowd.AddBot(index + 1, Vec3(-100.0f - 60.0f * static_cast<float>(index), 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
    }

    crowd.Run(Settle);
    std::vector<Vec3> places;
    for (const std::unique_ptr<Member> &member : crowd.members) {
        places.push_back(member->Feet());
    }

    // Pushed back a little, the last one still waits, as far as it asks for a turn.
    constexpr float LeastLeft = 226.0f;
    constexpr float MostLeft = 238.0f;
    Member &last = *crowd.members.back();
    while (WayLeft(last) < LeastLeft) {
        crowd.Place(last, last.Feet() - Vec3(1.0f, 0.0f, 0.0f));
        last.input.feet = last.Feet();
    }

    CHECK(WayLeft(last) < MostLeft);
    crowd.Frame();
    CHECK(last.output.waits);
    crowd.Run(Settle);
    places.back() = last.Feet();

    const float end = crowd.time + Watch;
    while (crowd.time < end) {
        crowd.Frame();
        for (std::size_t index = 1; index < crowd.members.size(); index++) {
            const Member &bot = *crowd.members[index];
            CHECK(bot.output.waits && bot.output.moveSpeed == 0.0f);
            CHECK(Length2D(bot.Feet() - places[index]) < 1.0f);
        }
    }
}

// A bot that finds itself nearer to a ladder in use than people wait goes back
// some way, over ground, and not past the ladder.
void TestMakesRoom() {
    constexpr float StandOff = 80.0f;
    for (const float aside : { 0.0f, 20.0f, -20.0f }) {
        Crowd crowd;
        crowd.AddClimber(9, 80.0f);
        Member &bot = crowd.AddBot(1, Vec3(150.0f, aside, 0.0f), Vec3(300.0f, 0.0f, Top));
        crowd.Run(3.0f);
        CHECK(bot.output.waits && bot.output.moveSpeed == 0.0f);
        const Vec3 takeoff = bot.route.Points()[bot.route.Next()].move == NavMove::Ladder
            ? bot.route.Points()[bot.route.Next() - 1].point
            : bot.route.Points()[bot.route.Next()].point;
        CHECK(std::fabs(Length2D(bot.output.goal - takeoff) - StandOff) < 1.0f);
        CHECK(Length2D(bot.Feet() - takeoff) > StandOff - 25.0f);
    }

    // On a ledge there is no such place: it stays where it is.
    const TestBox ledge { 200.0f, -30.0f, 240.0f, 30.0f, Top };
    Crowd crowd({ ledge });
    crowd.AddClimber(9, 80.0f);
    Member &bot = crowd.AddBot(1, Vec3(220.0f, 0.0f, Top), Vec3(-100.0f, 0.0f, 0.0f));
    crowd.Run(3.0f);
    CHECK(bot.output.waits && bot.output.moveSpeed == 0.0f && bot.Feet().z == Top);
}

// Nobody waits for a ladder where a lift comes down, here one beside it that is up.
void TestWaitsOffLift() {
    constexpr float WaitSeconds = 4.0f;
    // The lift's sides and its height.
    constexpr float West = 100.0f;
    constexpr float East = 200.0f;
    constexpr float South = 36.0f;
    constexpr float North = 146.0f;
    constexpr float Thickness = 8.0f;
    const std::vector<TestBrush> brushes = { WestLadder,
        Lift({ { West, South, 0.0f }, { East, North, Thickness } }, Top - Thickness),
        Button({ { 196.0f, 160.0f, 40.0f }, { 200.0f, 170.0f, 56.0f } }) };
    for (const float x : { 182.0f, 170.0f, 150.0f }) {
        for (const float y : { -12.0f, 0.0f, 12.0f }) {
            Crowd crowd({ Platform }, brushes);
            CHECK(crowd.graph.Movers().size() == 1);
            if (crowd.graph.Movers().size() != 1) {
                return;
            }

            const NavMover &mover = crowd.graph.Movers()[0];
            NavBrushState up;
            up.origin = mover.mapOrigin + Vec3(0.0f, 0.0f, mover.stops[1].offset);
            crowd.live.brushes = crowd.graph.WholeBrushes();
            crowd.live.brushes.Set(mover.model, up);
            crowd.AddClimber(9, 120.0f);
            const Vec3 goal(350.0f, 0.0f, Top);
            const Member &first = crowd.AddBot(1, Vec3(x, y, 0.0f), goal);
            const Member &second = crowd.AddBot(2, Vec3(x - 60.0f, y, 0.0f), goal);
            bool waited = false;
            bool under = false;
            const float end = crowd.time + WaitSeconds;
            while (crowd.time < end) {
                crowd.Frame();
                for (const Member *bot : { &first, &second }) {
                    waited = waited || bot->output.waits;
                    under = under || (bot->output.waits && mover.IsOver(bot->output.goal, -HullHalfWidth));
                }
            }

            CHECK(waited && !under);
        }
    }
}

// A bot whose turn comes and that is kept from the ladder is led there for two
// seconds and then left to its host; with others in line, its turn passes on and
// the time counts as waiting.
void TestKeptFromLadder() {
    constexpr float LedSeconds = 2.0f;
    struct Case {
        bool alone;
        float start;
        // When it gives up, at the latest.
        float latest;
    };
    // One is kept from where people wait too, where only its turns count, and the
    // last at the ladder's very foot, where its climb has begun.
    const Case cases[] = {
        { true, 60.0f, 0.0f },
        { false, 100.0f, 12.1f },
        { false, 60.0f, 20.1f },
        { false, 150.0f, 12.1f },
    };
    for (const Case &test : cases) {
        const bool alone = test.alone;
        Crowd crowd;
        Member &bot = crowd.AddBot(1, Vec3(test.start, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        LadderRequest rival;
        rival.entity = 2;
        rival.team = Ours;
        rival.entry = Vec3(ClimberX, 0.0f, Top);
        float led = 0.0f;
        float gaveUp = 0.0f;
        while (crowd.time < StartTime + 60.0f && gaveUp == 0.0f) {
            crowd.Tell();
            crowd.Update(bot);
            if (!alone) {
                // It never gets on either.
                crowd.live.ladders.Request(rival, crowd.time);
            }

            const bool leads = bot.output.steering && !bot.output.waits;
            led += leads ? crowd.params.frameSeconds : 0.0f;
            gaveUp = bot.events.empty() ? 0.0f : crowd.time - StartTime;
            crowd.time += crowd.params.frameSeconds;
        }

        if (alone) {
            CHECK(std::fabs(led - LedSeconds) < 0.1f && gaveUp == 0.0f);
        } else {
            CHECK(gaveUp >= 10.0f && gaveUp <= test.latest);
            CHECK(bot.Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED) == 1);
        }
    }
}

// A route in a world that was never told of players, or by a bot without the
// flag, does what it does without turns.
void TestNeverTold() {
    std::vector<std::vector<Vec3>> tracks;
    for (const int variant : { 0, 1, 2 }) {
        Crowd crowd;
        Member &bot = crowd.AddBot(1, Vec3(50.0f, 0.0f, 0.0f), Vec3(300.0f, 0.0f, Top));
        bot.flags = variant == 1 ? BB_MOVEMENT_LADDER_TURNS : 0;
        if (variant == 2) {
            crowd.AddClimber(9, 40.0f).team = Theirs;
            crowd.members[1]->state.origin.y = 500.0f;
        }

        std::vector<Vec3> track;
        for (int frame = 0; frame < 400; frame++) {
            if (variant == 2) {
                crowd.Tell();
            }

            crowd.Update(bot);
            crowd.Move(bot);
            crowd.time += crowd.params.frameSeconds;
            track.push_back(bot.Feet());
            CHECK(!bot.output.waits);
        }

        CHECK(bot.At(bot.goal));
        CHECK(crowd.live.ladders.All().empty());
        tracks.push_back(track);
    }

    for (const std::vector<Vec3> &track : tracks) {
        CHECK(std::equal(track.begin(), track.end(), tracks[0].begin(), [](const Vec3 &left, const Vec3 &right) {
            return left.x == right.x && left.y == right.y && left.z == right.z;
        }));
    }
}

// Numbers that are the same on every platform.
class Dice {
public:
    explicit Dice(std::uint32_t seed) : m_state(seed * 2654435761u + 1u) {
    }

    float Roll() {
        m_state = m_state * 1664525u + 1013904223u;
        constexpr float Range = 65536.0f;
        return static_cast<float>(m_state >> 16) / Range;
    }

private:
    std::uint32_t m_state;
};

// Eight bots go up and down, also while they fight now and then, and two people
// climb, stop and leave as they like. Nobody waits longer than allowed, hangs on
// the ladder longer than a climb and the way back take, or keeps a turn it does
// not use.
void TestRandomPlay() {
    constexpr int Seeds = 200;
    constexpr int TwiceSeeds = 5;
    constexpr float Seconds = 300.0f;
    constexpr int Bots = 8;
    constexpr float MaxWait = 10.1f;
    // A climb and the way back, after the time a route takes to notice that its
    // bot fell onto the ladder.
    constexpr float MostOnLadder = 16.1f + 3.1f;
    int landed = 0;
    int waitedInVain = 0;
    Crowd crowd;
    crowd.params.frameSeconds = 0.05f;
    const auto play = [&](std::uint32_t seed) {
        Dice dice(seed);
        crowd.members.clear();
        crowd.live = NavLive();
        crowd.time = StartTime;
        const auto place = [&dice](bool up) {
            return up ? Vec3(320.0f + 160.0f * dice.Roll(), -180.0f + 360.0f * dice.Roll(), Top)
                      : Vec3(-60.0f - 300.0f * dice.Roll(), -300.0f + 600.0f * dice.Roll(), 0.0f);
        };
        struct Clock {
            float waits = -1.0f;
            float hangs = -1.0f;
        };
        std::vector<Clock> clocks(static_cast<std::size_t>(Bots));
        for (int bot = 0; bot < Bots; bot++) {
            const bool up = bot % 2 == 0;
            crowd.AddBot(bot + 1, place(!up), place(up));
        }

        for (int person = 0; person < 2; person++) {
            crowd.AddClimber(Bots + 1 + person, 80.0f).alive = false;
        }

        while (crowd.time < StartTime + Seconds) {
            for (std::size_t index = static_cast<std::size_t>(Bots); index < crowd.members.size(); index++) {
                Member &person = *crowd.members[index];
                // One that gets to an end gets off.
                person.alive = person.alive && (person.climbs == 0.0f || person.state.velocity.z != 0.0f);
                constexpr float ChangesPerSecond = 0.3f;
                if (dice.Roll() > ChangesPerSecond * crowd.params.frameSeconds) {
                    continue;
                }

                const float choice = dice.Roll();
                if (!person.alive) {
                    person.state.origin.z = StandingHalfHeight + (choice < 0.5f ? 0.0f : Top);
                    person.alive = true;
                    person.climbs = choice < 0.5f ? 200.0f : -200.0f;
                } else {
                    person.alive = choice < 0.6f;
                    person.climbs = 200.0f * (dice.Roll() < 0.4f ? 0.0f : (dice.Roll() < 0.5f ? 1.0f : -1.0f));
                }
            }

            crowd.Frame();
            for (std::size_t index = 0; index < clocks.size(); index++) {
                Member &bot = *crowd.members[index];
                Clock &clock = clocks[index];
                clock.waits = !bot.output.waits ? -1.0f : (clock.waits < 0.0f ? crowd.time : clock.waits);
                clock.hangs = !bot.Hangs() ? -1.0f : (clock.hangs < 0.0f ? crowd.time : clock.hangs);
                CHECK(clock.waits < 0.0f || crowd.time - clock.waits < MaxWait);
                CHECK(clock.hangs < 0.0f || crowd.time - clock.hangs < MostOnLadder);
                constexpr float FightsPerSecond = 0.1f;
                constexpr float CalmsPerSecond = 0.5f;
                const bool busy = (bot.flags & BB_MOVEMENT_BUSY) != 0;
                if (dice.Roll() < (busy ? CalmsPerSecond : FightsPerSecond) * crowd.params.frameSeconds) {
                    bot.flags ^= BB_MOVEMENT_BUSY;
                }

                if (bot.At(bot.goal)) {
                    bot.goal = place(bot.goal.z < 1.0f);
                }
            }

            for (const LadderTurn &turn : crowd.live.ladders.All()) {
                constexpr float Slack = 0.1f;
                CHECK(crowd.time - turn.lastAsked < 0.5f + Slack);
                CHECK(!turn.granted || crowd.time - turn.usedAt < MountSeconds + Slack);
            }
        }

        std::vector<float> result;
        for (const std::unique_ptr<Member> &member : crowd.members) {
            landed += member->Count(BB_ROUTE_EVENT_LANDED, BB_ROUTE_CAUSE_TIME);
            waitedInVain += member->Count(BB_ROUTE_EVENT_FAILED, BB_ROUTE_CAUSE_WAITED);
            result.push_back(member->state.origin.x);
            result.push_back(member->state.origin.y);
            result.push_back(member->state.origin.z);
            result.push_back(static_cast<float>(member->events.size()));
        }

        return result;
    };
    for (int seed = 0; seed < Seeds; seed++) {
        const std::vector<float> first = play(static_cast<std::uint32_t>(seed));
        CHECK(seed >= TwiceSeeds || play(static_cast<std::uint32_t>(seed)) == first);
    }

    CHECK(landed > Seeds * Bots);
    CHECK(waitedInVain > 0);
}

} // namespace

int main() {
    TestPlayersOnLadders();
    TestTurns();
    TestEnemiesIgnored();
    TestBothEnds();
    TestCampedLadder();
    TestWaitEnds();
    TestTwoCampedLadders();
    TestOtherWay();
    TestLooksOnTurningBack();
    TestMeetsPerson();
    TestBusyHalfWay();
    TestPersonAboveFloor();
    TestLeavesAboveGround();
    TestFloorHalfWay();
    TestDropsBesideLadder();
    TestCornerBeforeLadder();
    TestTurnsStopWhileHolding();
    TestTouchesOnAndOff();
    TestHeldFromBothSides();
    TestStuckAlone();
    TestTurnGivenBack();
    TestBusy();
    TestBusyAlone();
    TestGoalGoneWhileWaiting();
    TestLongLine();
    TestMakesRoom();
    TestWaitsOffLift();
    TestKeptFromLadder();
    TestNeverTold();
    TestRandomPlay();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d ladder turn check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("ladder turns: all checks passed");
    return 0;
}
