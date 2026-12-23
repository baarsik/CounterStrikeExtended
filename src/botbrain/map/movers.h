#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "botbrain/botbrain.h"
#include "map/brushes.h"
#include "map/bsp.h"
#include "vec3.h"

namespace cse::botbrain {

// The most lifts and teleports of a map that navigation looks at, far more than
// any map has.
constexpr std::size_t MaxMovers = 64;
constexpr std::size_t MaxTeleports = 256;
// The most places beside a stop to get on and off at.
constexpr std::size_t MaxBoardings = 4;
// The most places for players to stand on a lift, and to wait beside a stop.
constexpr std::size_t MaxRideSpots = 8;
constexpr std::size_t MaxWaitingPlaces = 8;
// Players that stand about this far apart along x or y do not touch.
constexpr float PlayerSpacing = 36.0f;

// How far apart two places are along x or y, whichever is more: players are boxes.
inline float Apart(const Vec3 &left, const Vec3 &right) {
    return std::max(std::fabs(left.x - right.x), std::fabs(left.y - right.y));
}

// A player walks onto a lift to at least this far from the sides of its box: its
// hull, 16 to each side, is then all over it.
constexpr float RideInset = 20.0f;
// Getting on begins this near the box, where a route's special moves may begin.
constexpr float BoardingReach = 48.0f;

// A button beside a stop that a player uses, and where to stand for that.
struct NavButton {
    int model = 0;         // 0: none
    Vec3 point;            // the button's middle
    // Its box in the world.
    Vec3 mins;
    Vec3 maxs;
    Vec3 feet;
    float delay = 0.0f;    // until its target moves
    float wait = 0.0f;     // until it can be pressed again
};

// Ground beside a stop from where one walks onto the mover.
struct NavBoarding {
    int area = -1;
    Vec3 feet;
    // The stop's button is a walk away that leads neither under nor over the
    // mover, short enough to get back in time: rides begin only at such places.
    bool calls = false;
    // There is room to both sides on the way onto the mover.
    bool wide = false;
};

struct NavStop {
    float offset = 0.0f;   // of the mover from where the map drew it, along z
    float floorZ = 0.0f;   // feet height on the mover here
    NavButton button;
    // Who presses it stands where others get on.
    bool busyButton = false;
    std::vector<NavBoarding> boardings;   // nearest to ride first
    // Where to wait for the mover without standing in the way of who gets off,
    // nearest to ride first. From each it is a straight walk to the button and to
    // the boardings that call. There may be none.
    std::vector<Vec3> waits;
};

// A door that goes straight up or down with room for players to stand on it.
struct NavMover {
    int model = 0;
    // The entity's origin in the map: what it has moved by since is its offset.
    Vec3 mapOrigin;
    // Its box in the world where the map drew it.
    Vec3 mins;
    Vec3 maxs;
    // The first is where it rests when a round begins.
    std::array<NavStop, 2> stops;
    float travelSeconds = 0.0f;
    // It stays at either stop until a button sends it away.
    bool stays = false;
    // Where to stand on it, x and y.
    Vec3 ride;
    // Where players stand on it: all such places, of which ThinSpots leaves those for
    // several, in the order they are taken. ride is one of them.
    std::vector<Vec3> spots;

    // The stop that is lower down.
    std::size_t LowerStop() const {
        return stops[1].offset < stops[0].offset ? 1 : 0;
    }

    // Whether it rests at a stop.
    bool IsAt(std::size_t stop, const NavBrushState &state) const;
    // Whether it rests anywhere.
    static bool Rests(const NavBrushState &state);
    // How far it is from where the map drew it.
    float Offset(const NavBrushState &state) const {
        return state.origin.z - mapOrigin.z;
    }

    // Whether the feet are over its box in x and y, at least so far from its
    // sides; negative: at most so far beyond them.
    bool IsOver(const Vec3 &feet, float inset) const;
    // The nearest place to feet that is RideInset from the sides of the box.
    Vec3 Inside(const Vec3 &feet) const;
};

// How long a ride takes a player that has come to its start with the mover
// there, and what it takes longer with the mover as it is: infinite when nothing
// is known of that.
float RideSeconds(const NavMover &mover, std::size_t stop);
float RideWait(const NavMover &mover, std::size_t stop, const NavBrushState *state);

// What the bots of a world know of each other at lifts. A mover starts some time
// after its button was pressed, and nobody then has to press again. Teammates
// agree who presses it and where each waits and stands on the mover. Nobody sends
// off one that a teammate stands across the edge of or is getting off, and nobody
// steps where a teammate stands: half on a lift one is caught between that and the
// next floor.
class MoverUse {
public:
    // Which of some places a bot has; None when they are all taken.
    static constexpr std::size_t None = std::numeric_limits<std::size_t>::max();

    // Somebody pressed the button that starts the mover in delay seconds. A
    // press before that one took effect keeps its time.
    void Press(int model, float time, float delay);

    // In how many seconds the mover starts because of a press: at least
    // -StartSlack, infinite when it is waiting for none.
    float StartsIn(int model, float time) const;

    // Where all players are at time.
    void SetPlayers(const std::vector<NavMover> &movers, const bb_player_state *players, std::size_t count,
        float time);

    // A bot takes a mover from a stop and is at feet, with such a speed over
    // ground. Bots say so in each update while they do; one that has not for a
    // moment has given it up. What the functions below keep for a bot they keep only
    // while it does.
    void Come(int entity, int team, int model, std::size_t stop, const Vec3 &feet, float speed,
        float time);

    // Whether it is for this bot to press the button of its stop, which is at
    // button: of the teammates there the nearest one, if there is one of those that
    // are off the mover, until somebody pressed or it passes that on.
    bool Calls(int entity, bool on, const Vec3 &button, float time);
    // Since when it is.
    float CallsSince(int entity) const;
    // It could not press for now, for others are still on the mover: it has its
    // time from here on.
    void HoldCall(int entity, float time);
    // It gets no nearer to the button: a teammate tries. False when there is none.
    bool PassCall(int entity);
    // Whether a teammate from the same stop is about to get onto the mover, or on it
    // and still walks to its place.
    bool OthersBoard(int entity) const;
    // Whether a teammate at the other stop takes the mover too.
    bool OthersCome(int entity) const;
    // Whether a teammate from the other stop is still on the mover, whose floor is at
    // floorZ, or over its edge.
    bool OthersLeave(int entity, const NavMover &mover, float floorZ) const;

    // Whether a teammate from the same stop is on it, or over its edge.
    bool OthersRide(int entity, const NavMover &mover, float floorZ) const;

    // Which of its stop's places to wait the bot has: of those that are free when
    // it asks first one with little way there and from there onto the mover.
    std::size_t WaitAt(int entity, const NavMover &mover);
    // It does not get there: it looks for another one the next time.
    void WaitElsewhere(int entity);
    // Which of the mover's places to stand on it the bot has: ride when it is the
    // only one from its stop, else the first that is free. One where a teammate
    // stands who has not said so is taken. A bot on the mover makes room for others
    // while there is time to.
    std::size_t StandOn(int entity, const NavMover &mover, float floorZ, bool hasTime, float time);
    // It does not get onto the mover this time.
    void GiveUpSpot(int entity);

    // The bot is on its way onto or off the mover with so far to go; infinite: it
    // is not. Whether it may go on: false with a teammate close by that has less and
    // gets on.
    bool Goes(int entity, float left, float time);

    // Whether the mover, whose floor is at floorZ, may be sent off from the stop it
    // is at, or None: no teammate stands across its edge, gets off or walks about
    // on it.
    bool IsClear(const NavMover &mover, float floorZ, std::size_t at, int entity, int team, float time) const;

    // Whether no teammate of entity on or beside a lift is where the feet of
    // another are to be, but for those on their way onto or off it; true when
    // nothing was told of lately.
    bool HasRoom(int entity, int team, const Vec3 &feet, float time) const;

    // Whether a teammate from the same stop takes the mover too.
    bool HasCompany(int entity) const;

    // Forgets the presses and who takes which mover, not where players are.
    void Clear() {
        m_calls.clear();
        m_riders.clear();
    }

    // A mover may start this much later than its button says.
    static constexpr float StartSlack = 0.5f;

private:
    struct Call {
        int model = 0;
        float pressedAt = 0.0f;
        float startsAt = 0.0f;
    };

    struct Player {
        int entity = 0;
        int team = 0;
        Vec3 feet;
        float speed = 0.0f;
    };

    // A bot that takes a mover.
    struct Rider {
        int entity = 0;
        int team = 0;
        int model = 0;
        std::size_t stop = 0;
        Vec3 feet;
        float at = 0.0f;
        bool on = false;
        bool calls = false;
        // It had its turn to press and did not get to the button.
        bool passed = false;
        float callsSince = 0.0f;
        // When it last moved.
        float movedAt = 0.0f;
        std::size_t wait = None;
        // The place to wait it did not get to.
        std::size_t shunned = None;
        std::size_t spot = None;
        float left = std::numeric_limits<float>::infinity();
    };

    Rider *Find(int entity);
    const Rider *Find(int entity) const;
    // Whether a teammate from the same stop, or from the other one, is on or over a
    // mover whose floor is at floorZ.
    bool AnyOver(int entity, const NavMover &mover, float floorZ, bool sameStop) const;
    // Whether a teammate at the same mover as rider, and at the same stop if that
    // counts, has a place.
    bool IsTaken(const Rider &rider, std::size_t Rider::*place, bool anyStop, std::size_t number) const;

    std::vector<Call> m_calls;
    std::vector<Player> m_players;
    std::vector<Rider> m_riders;
    // Long ago before the first time.
    float m_toldAt = std::numeric_limits<float>::lowest();
};

// The lifts of a map, in the order of its entities, without buttons and
// boardings, which take the graph's ground.
std::vector<NavMover> FindMovers(const Bsp &map);

// Whether a player standing at feet beside a stop walks straight onto the mover
// and to where one stands on it.
bool Boards(const Bsp &map, const NavMover &mover, std::size_t stop, const Vec3 &feet);

// Whether a player has SideRoom to both sides on its way from feet onto the mover at
// a stop.
constexpr float SideRoom = 16.0f;
bool HasSideRoom(const Bsp &map, const NavMover &mover, std::size_t stop, const Vec3 &feet);

// Picks the places on a mover for several players, once its boardings are known.
void ThinSpots(const Bsp &map, NavMover &mover);

// The buttons a player uses to send a mover away, with no place to stand yet.
std::vector<NavButton> FindButtons(const Bsp &map, const NavMover &mover);

// Whether a player standing at feet reaches and sees a button.
bool Reaches(const Bsp &map, const NavButton &button, const Vec3 &feet);

// A trigger that puts a player somewhere else.
struct NavTeleport {
    Vec3 mins;
    Vec3 maxs;
    // Where its feet come out, unless that is not known.
    bool leads = false;
    Vec3 to;
};

// The teleports of a map that take players, in the order of its entities.
std::vector<NavTeleport> FindTeleports(const Bsp &map);

} // namespace cse::botbrain
