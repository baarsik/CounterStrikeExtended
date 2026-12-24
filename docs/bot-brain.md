# Bot brain library

`src/botbrain/` is a game-independent library for bot decisions. It is the
place for map knowledge, human-like motor control and learned policies, and it
is designed so the same code can run inside the Counter-Strike server and over
recorded demos.

The library includes no engine or GameDLL headers. Its whole interface is the C
header [`botbrain.h`](../src/botbrain/include/botbrain/botbrain.h):

- A **world** (`bb_world`) holds per-map knowledge. Create one per map; give
  it the map's `.bsp` and `.nav` data for policies that need geometry and
  routes.
- A **bot** (`bb_bot`) belongs to a world and has a policy.
- A **coordinator** (`bb_coordinator`) belongs to a world and sends the
  players of one team where a team of players would go, and its bots to back
  up a teammate in a fight (see [Coordinator](#coordinator)).
- A **route** (`bb_route`) belongs to a world and leads one player over the
  navigation the world generates from the map's geometry (see [Generated
  navigation](#generated-navigation)).
- A **snapshot** (`bb_snapshot`) describes what a bot needs for one decision:
  players, round state, the host's own command for this tick (`fallback`) and
  what the host means the bot to do (`intent`, see [Intent](#intent)).
- `bb_bot_think` turns a snapshot into a **command** (`bb_command`), the fields
  of the engine's `usercmd_t` that a bot can set.

Snapshots are plain data so a demo parser can produce them as well as the game.
Keep features derived from snapshots inside the library, so training data and
live bots see identical inputs.

Two policies exist. `BB_POLICY_PASSTHROUGH` returns the fallback command
unchanged. `BB_POLICY_LEARNED` runs a model (`bb_model`, see [Learned
policy](#learned-policy)) and needs a world with map data. `bb_bot_think`
rejects malformed snapshots and non-finite commands and then leaves the output
untouched, so the host keeps its own command.

## Map geometry

[`map/bsp.h`](../src/botbrain/map/bsp.h) reads a map's version 30 BSP file
from memory, so the server and offline tools load the same geometry the engine
does:

- **Traces** port the engine's `PM_RecursiveHullCheck` over the point,
  standing (`-16 -16 -36` to `16 16 36`) and ducking (`-16 -16 -18` to
  `16 16 18`) hulls. Movement traces include solid brush entities as they spawn
  (`func_wall`, `func_breakable`, doors, `func_pushable`, `func_conveyor`);
  sight lines include only those drawn opaque, so glass and grates are seen
  through. Doors are treated as closed and breakables as intact; only the
  generated navigation knows what broke. Smoke is not modelled.
- **Potential visibility** mirrors the server's entity culling: a box is
  potentially visible when one of its leaves is in the merged visibility of
  the leaves within 8 units of the view origin (`SV_FatPVS`). Players outside
  that set are never in a demo's packets.
- **Entities** come from the entity lump with their keys, origins and brush
  model bounds.

[`map/nav.h`](../src/botbrain/map/nav.h) reads ZBot's navigation mesh
(`maps/<map>.nav`, versions 1 to 5): areas with their corner heights and
one-way links. `AddLadders` links the areas at the ends of every `func_ladder`
both ways, as ZBot does when it loads a map. Area lookup follows ZBot
(`GetNavArea`, 120 units below a position at most), and `PathField` holds the
shortest walking distance from every area to a goal. A mesh records the size
of the BSP it was generated for; use the same `.nav` files for training and
for the server.

### Generated navigation

ZBot's meshes are hand-tuned files from 2004 that know one player: gravity
800, a 45-unit jump and running at 250. The library also generates its own
navigation from a map's collision hulls alone, for any gravity, speed and
jump height, as `World::BuildGraph` does for every world the server creates
(0.2 to 1 s on stock maps):

- **Clear spans.** `Bsp::ClearSpans` walks a clip hull's BSP down a vertical
  line in one pass and returns the heights at which a hull's origin is
  clear, brush entities included. A span's bottom is a floor; the ducking
  hull's span says how high a player can stand there (36 units of room
  stand, less only crouch). Doors count as open and breakables as intact
  (`TraceMask::Navigation`), and once more as broken (`TraceMask::Broken`).
- **Movement.** [`map/movement.h`](../src/botbrain/map/movement.h) ports
  `pm_shared` for dry ground and air: friction, acceleration, stepping, air
  strafing, ducking in the air (which lifts the feet 18 units), gravity in
  half steps around each 10 ms frame, Counter-Strike's jump stamina, the
  bunnyhop speed crop and the long jump module, under `MovementParams`
  (`sv_gravity`, `sv_maxspeed`, `jump_height` and the rest).
- **Samples.** Every 16 units across the map, each floor under the column's
  centre (or a third of a cell off it, where only there a hull fits or
  stands, as in corridors little wider than a player) is a sample, flagged
  crouch only, water or hazard (`trigger_hurt`, slime, lava).
- **Links** between samples record what they ask of a player rather than
  whether one can: walks (stepping up to 18 units, or under a low ceiling
  without the step's lift, as the engine tries both) and crouch walks;
  drops with their fall, off ground where only crouching fits ducked all the
  way down, as out of a vent; jumps and crouch jumps with their rise, where the
  hull fits through the arc; gaps, found by simulating a running jump with
  `PlayerMover` frame by frame, with the slowest run-up that still lands;
  and ladders, joining every floor along a `func_ladder` that sees it. Each
  ladder link names its ladder (`NavLink::record` in `NavGraph::Ladders()`):
  the box, and the side of it that has room for a climber.
- **Areas.** Samples that walk to each other both ways on one plane merge
  into rectangles of up to 16 by 16 cells; ground no player reaches from a
  spawn (roofs, sealed spaces) is dropped. An area link keeps the boundary
  it crosses.
- **Breakables.** One graph holds a map's `func_breakable` brushes both whole
  and broken, so nothing is generated anew when one breaks. A link that leads
  through one or two of them names their models (`NavLink::breaks`), and so
  does ground that is only there without one (`NavNode::needs`), as the floor
  below a crate; ground on top of one names it as its `support`. Ground no
  player reaches while all are whole, as in a sealed room, is kept and flagged
  `NavConditional`. A world is told how these brushes are
  (`bb_world_brushes` lists them, `bb_world_set_brushes` tells): whole, broken,
  or with less health. Those that only a trigger breaks, of material 7 or
  without a finite health count as walls.
- **Learned ways.** Between places that no jump of the generator's joins, in none
  of its directions or with a run-up it does not try, a map may have
  [ways learned from people](#learned-ways). They are links of a kind of their
  own (`NavMove::Way`), tried anew by a simulated player whenever a graph is
  built, and left out where that one does not land. Ground that only they reach
  is kept and flagged `NavConditional`, if a player gets back from it.
- **Lifts.** A `func_door` that goes straight up or down by 72 units or more, with
  room for a player to stand on it and ground to get on from at both ends of its
  way, its stops, is a lift (`NavGraph::Movers()`,
  [`map/movers.h`](../src/botbrain/map/movers.h)). The ground it comes down to names it (`NavNode::under`), and a pit under
  it is flagged `NavUnderMover`. Bots take a lift (`NavMove::Ride`) only when it
  stays where it was sent and a button that players use is a straight walk from
  the place beside the stop where they get on, one that leads neither over the
  lift nor under it. Of the maps at hand only cs_siege has such a lift; as_oilrig's,
  which comes back by itself, is only kept from under. A ride counts as the press,
  the button's delay, the way and a second to get on and off, and what the lift
  still has to come: on cs_siege 8.8 s with the lift there and 16.7 s with it at
  the other stop, against more than 8,500 units on foot. Nobody is led into a pit
  under a lift, nor onto ground that a lift may come down to while it is not at
  rest there; who is there already is led out. A lift the world was not told of is
  not taken.
- **Teleports.** Ground that touches a `trigger_teleport` leads only to where that
  puts a player (`NavMove::Teleport`), in no time. Where that is not known, as
  with a master or without a target, it leads nowhere. No stock map at hand has
  one.
- **Ability.** `NavAbility` (gravity, jump speed, running speed, safe fall
  height) decides at query time which links a player can take: a jump needs
  its rise within the jump's height, a gap its span within the run-up speed
  times the time in the air, a drop its fall within the safe fall height. A
  gap may lead up to where the jump alone does not lift the feet: landing
  ducked lifts them 18 units more. One graph serves low gravity, heavy
  weapons and tired jumps alike.
- **Paths.** `FindPath` is A* over areas by time. A drop off crouch-only
  ground more than 52 units high costs 2 s more than the way across and the
  fall, in proportion more for slower players: that is about how long a ducked
  player creeps over the edge, so a ladder or a detour that is quicker wins.
  A `NavQuery` may delay
  links, each named by its area and its place among the area's links
  (`NavKey`): one that opens in some seconds costs nothing when the player
  gets there later, else the wait, so a way around wins where it is quicker;
  one that never opens is left out. A player that breaks things
  (`NavAbility::breaks`) pays 2.5 s and what a knife takes for each breakable on
  its way (`BreakCost`: 3 s for a vent grate of 20 health), 2 s of it for being
  heard, so a pane that saves a second stays whole. One with over 200 health, one
  that explodes and one the world was not told of are walls until they are
  gone. `Smooth` pulls a path
  tight through the area boundaries (the simple stupid funnel algorithm),
  keeping each special move's takeoff and landing.

[`map/route.h`](../src/botbrain/map/route.h) leads one bot along such a path
(`bb_route_*` in the interface): it plans for the bot's movement, replans when
the destination moves, the bot strays or falls, and every three seconds, and
gives the goal a distance ahead along the way. Walking stays the policy's;
through a jump, crouch jump, gap, drop, ladder, lift or teleport the route moves the bot
itself, from the takeoff to the landing, jumping at the edge and ducking in
the air where the move needs it, and aims the view on ladders. A drop off
crouch-only ground keeps the bot ducked until it lands. A move that
has not landed after 2.5 s failed, and the route plans
around it for 20 s: planned again at once, a bot blocked at a takeoff on
de_dust2 tried the same jump for 8 s and more. A ladder may take 8 s and a
ducked drop 7 s, longer for a player slower than 250 units a second and at
most 12 s, as friction near a ledge all but stops a ducked player. A ducked
drop also fails as soon as the bot stands more than 20 units below its landing.

- **Breaking.** With `BB_MOVEMENT_BREAKS` a route leads through breakables where
  that is quicker, and has the bot break them (`BB_ROUTE_BREAK`): turn the view
  toward `look`, from 128 units before the way narrows with a gun, walk up to it,
  and attack while the view is on it. It begins once a line from the eye reaches
  the breakable itself, not only the box around it: broken fences and slanted
  boards leave much of that box empty, so where the middle of the way shows
  nothing it looks for a point that does. The attack
  button goes down and up every 0.1 s, so a pistol fires each time.
  `BB_ROUTE_KNIFE` says that a knife reaches. In front of a grate that a jump
  leads through the bot stays upright, as ducked it would look at the wall below.
  One that has come to a breakable and gets no view of it for 3 s gives it up.
  The route also gives up after twice
  what a knife takes and 3 s more, however often the bot was called away
  meanwhile, and plans around the breakable as around a failed move. While the
  bot fights or has its hands full (`BB_MOVEMENT_BUSY`) it breaks nothing and no
  time runs. A teammate in the line of fire (`BB_MOVEMENT_NO_SHOT`) is waited for
  5 s; after that the breakable counts as opening 10 s later, for this route
  alone. When somebody else breaks it first, the bot walks on. When a
  breakable changes, routes plan again, also for a bot that breaks nothing:
  it uses the ways that others opened.
- **What a route avoids.** A failed move closes every special link between the
  same two places, so a crouch jump is not tried where the jump just failed. It
  stays closed when the bot is sent elsewhere and back, until its time is over
  or a new round begins (`bb_world_new_round`).
- **Blocked ways.** The graph knows nothing of a locked door, a crate that was
  pushed into a passage or a wall that a map puts up. With
  `BB_MOVEMENT_SHARES_BLOCKS` the host tells the route after every command where
  the player's keys pushed and what stands there (`bb_route_push`). A player on
  the ground that pushes along its way for 1 s at less than a quarter of its
  speed is stuck: the link before it, and those that lead back, are left out of
  its plans for 20 s where another way is quicker than the wait. It also reports
  them to its world ([`map/blocks.h`](../src/botbrain/map/blocks.h)). One report
  closes nothing for others, as a player may be stuck through its own fault. When a
  second player reports the same link within 160 s, all routes of the world plan
  around it for 20 s, then for 40, 80 and at most 160 s when somebody finds it
  still blocked after it opened. Failed special moves and breakables that did not
  break are reported as well, and a special move that lands opens its way again.
  A block delays a way rather than closing it, so where there is no other the
  players keep trying. People and moving doors make way: they are no reason for a
  report, and only after 3 s does the player itself look for another way, for
  10 s. A new round forgets all of it.
- **Learned ways.** With `BB_MOVEMENT_WAYS` a route also takes the
  [ways learned from people](#learned-ways) that the world was given. The route
  moves the bot to the start of the run-up, 48 or 24 units before the takeoff,
  lets it get slower than 100 units a second there, and runs, jumps and ducks as
  the simulated player did that tried the way (`SteerWay` in
  [`map/ways.h`](../src/botbrain/map/ways.h) moves both). A bot that comes running
  along the line does not slow down where that was found to land as well. A way
  that has not landed after 3 s failed, and so did one whose bot jumped and then
  gets nowhere for 0.4 s. Two bots that head for the same start would push
  each other away from it, so a team's bots go one at a time: while another is
  within 96 units of a start and heads for it, the way counts as opening 2 s
  later, and a bot with nothing quicker follows behind. One that is held up all
  the same goes on from where it stands after 0.4 s. Without the flag a bot gives
  its run-up up, which is no failure. The server's adapter takes the flag from
  bots that ZBot moves, that wait for their team or that throw a grenade: they
  would run past the takeoff without the jump.
- **Climbing.** On a ladder the game reads the movement keys as bits, turned by
  the view and its pitch: what pushes into the ladder's face becomes speed up,
  what pushes away from it speed down, and nothing but a jump moves a player away
  from the face. The route therefore holds only the forward key and turns the
  view: 60 degrees up at the ladder or down away from it, which climbs at 273
  units a second. On the way it drifts sideways to where the landing lies, or to
  where a hatch lets it through, and ducks only below a ceiling, as a ducked
  player climbs at a third of the speed and does not get off the ground at the
  foot; into a crouch-only place it stays ducked until it stands there. At the
  height of its landing it moves along the face, goes over the top,
  lowers itself onto the floor or jumps off, whichever leads there; a jump leaves
  the face at 270 units a second, so in the air the bot brakes for a narrow
  ledge. On the way down it slows before the edge and looks down at the ladder as
  it steps off: with a level view the first touch throws a player up. A bot that
  comes to a ladder round a corner goes by the takeoff. At the foot of a ladder a
  climb has not failed, the bot goes up again, unless it is cut off from the
  ladder there: then it fails at once. After a climb the route moves the bot on
  for 48 units and has it look level again, for a second at most, so that it does
  not stand where the next one gets off: first out of the ladder's reach, along
  the face where the ladder's hole or an entity is under the bot, as nothing else
  moves a player there. A bot that hangs still on a ladder for
  half a second without a climb on its route, having fallen there, or goes up and
  down on it for 3 s, climbs to the nearer end first; that is no move of its way
  and is not reported. On a ladder a bot plans no throw, puts a grenade away
  whose pin is in, and holds on to one whose pin is out.
- **Turns on ladders.** With `BB_MOVEMENT_LADDER_TURNS`, and as long as the host
  tells the world where its players are (`bb_world_set_players`), a team's bots
  take turns ([`map/ladders.h`](../src/botbrain/map/ladders.h)). From 240 units
  before a ladder on a bot asks for its turn. Who came first goes first; one
  goes after another that climbs the same way once that is on the ladder and 100
  units up or down it, and the other way only when the ladder is empty. A turn
  that is not used within 2 s, or by one that has been off the ladder again for
  that long, goes to the next in line, and one not asked for within 0.5 s is
  over; one that has got off keeps it until it has made room, for a second at
  most. A drop down a ladder's shaft that a climb leads down as well is no way
  for them: who falls there catches the ladder. Whoever has to wait
  (`BB_ROUTE_WAIT`) stands 80 units before the ladder, behind one other 128 and
  behind more 176, where the fourth and later ones stand around the third, and
  goes another way as soon as that is quicker: a player that stands on a ladder
  is expected to stay as long again as it has. After waiting 10 s in all the bot
  plans without the ladder for 20 s, so somebody who camps there costs it no
  more, and nobody waits for ever. On the ladder a bot keeps 84 units from a
  teammate ahead. It holds on for 2 s when that one stands, and climbs back when
  it stays or comes toward it. A climb may take 8 s and the way back 8 s more,
  then the bot jumps off. Each team has its own line, and enemies change nothing
  in it. A player whom no route leads takes no turns, but counts as somebody on
  the ladder. A bot in a fight does not stand and wait, but does not climb out
  of turn either.
- **Rides.** With `BB_MOVEMENT_RIDES` a route takes lifts, and while it does it says
  `BB_ROUTE_RIDE`. The bot walks to the button, looks at it and asks for
  `BB_BUTTON_USE` once, stands still on the lift until it stops, and walks off. While
  the lift is elsewhere it waits beside it, never under it and out of the way of who
  gets off. A press that starts nothing is made again, three in all.
- **Rides together.** Bots of a team at one stop agree who presses: the one nearest
  the button, or the next when it gets no nearer. The others step on one after the
  other while the lift is there, each to a place of its own, once those from the
  other stop are off. Nobody presses while a teammate is half on the lift or gets
  off, up to 3 s while others still step on, and up to 6 s for a lift that teammates
  at the other stop can bring. Who finds no room waits for the next trip.
- **Rides that fail.** After three presses for nothing, or when the ride takes longer
  than two trips and some patience, it failed. On cs_siege that is 25 s, with 8 s more
  for a bot that has got onto the lift and 15 s more for one that a full lift left
  behind. The lift is then closed to that bot for 60 s, and to its teammates only with
  shared blocked ways, once a second bot has failed there. A bot in a fight
  does as it likes while the lift rests, but is not led off a moving one, and its goal
  is no further than the place beside the lift, so that it does not walk onto one
  that is away. One that finds itself on a lift without a ride plans from the stop it
  comes to, or goes back to the ground beside it when it stands across the edge.
- **Climbs go on.** When the destination is taken away on a ladder, the route
  still sees the bot to the end of the climb, so the host updates the route
  then too. Any other move ends with its destination.
- **Starting afresh.** A new round, feet that moved faster than a player can or
  a second without updates mean that the bot is somewhere else: the route
  drops what it was doing, plans from there, and nothing counts as failed.
- **The freeze period.** With `BB_MOVEMENT_FROZEN` the route shows the way but
  begins no move, and no move's time runs.

The update in which a move ends says so in `bb_route_result::event`: what it
was, from where to where, how long it took and whether it landed.

`nav_bench <maps dir> <map>...` (built with the native fixture) reports build
time, samples, areas and links, coverage against ZBot's mesh, and paths
between the goals. On de_dust2, de_inferno, de_nuke, de_train and de_storm
the generated ground covers 92 to 99.5% of the ZBot area centres a player
fits on (most of the rest are ZBot areas drawn below boxes they lie on or in
sky brushes), plans take about 0.1 ms, and most smoothed paths between the
goals run within 15% of ZBot's walking distances, which go from area centre
to area centre. Short trips differ more. The line `breakables:` counts what a
map's breakables add, and `breaking:` below each way gives the same way for a
player that breaks things, with the models it breaks. On de_nuke the vents
join the bomb sites behind grates: the way between them is 4,023 units long
around them and 1,741 through two of them. The line `ladders:` counts the ladder
links a simulated player that never drops instead gets up and down from their
takeoffs, and from places around those, moved by the game's rules for ladders. The
lines `plans:` give how long
planning those paths takes, alone, with up to 128 delays on links along them,
and `breaking`. `one walk blocked:` closes each walk of the paths between the
goals, both ways, for 20 s for a player that comes to the area before it: how
many of them it had better wait for, and how much later it arrives around the
others. On de_dust2 that is 14 of 385, and a median of 0.3 s and a tenth over
7.1 s for the rest. `pushes:` is what a route takes to look at a push. With
`--ways <directory>` before the maps' directory, `ways:` says how many of a
`<map>.bbways` file's ways the graph takes, how much longer it takes to build
with them, and how many ways between the goals are quicker, by how much at most,
or longer. The 77 ways of de_dust2 take 0.3 s and make 5 of 12 ways between the
goals quicker, by up to 1.1 s; the 39 of de_nuke take 0.3 to 0.4 s and make 3
quicker, by 0.2 s. The search enters each area at one place, the one reached first,
so a learned way can also cost it a little: 0.05 s on one way of de_dust2 and 0.2 s
on two of de_inferno.

Map files are untrusted input. Loading checks every lump, index and
visibility row, and rejects node graphs with cycles or paths deeper than 1024
nodes; compilers that share identical clip subtrees are supported. Every stock
Counter-Strike and Half-Life map loads, and no live player position in the
local demo corpus lies in solid for its hull.

### Looking at it

With `bot_brain_nav_log 1` the server prints how learned bots fare on their
routes to its console, and with `2` the moves that landed as well; the default
`0` prints nothing. The adapter's
[`bot_brain_nav.cpp`](../src/cstrike/regamedll/bot_brain_nav.cpp) writes them:

```
bot_brain: map de_nuke crc 97408a07 ways 0
bot_brain: failed de_nuke (632 -1144 -415) -> (700 -1144 -415) gap time after 2.5 s enemy no
bot_brain: landed de_nuke (820 -1390 -416) -> (820 -1434 -416) drop after 0.9 s enemy no
bot_brain: blocked de_nuke (632 -1144 -415) -> (648 -1144 -415) strikes 2 for 40 s by func_door
bot_brain: stuck de_nuke (632 -1144 -415) pushing 5.0 s to (700 -1144 -415)
bot_brain: crushed as_oilrig (-14 320 -649) by func_door
bot_brain: moves de_nuke jump 40/42 0.7 s, ladder 11/12 2.1 s
```

- `map` comes before a map's first line and has the CRC demos record for the
  map, and how many [learned ways](#learned-ways) its navigation has.
- `failed` and `landed` give a move's takeoff and landing as feet positions, its
  name (`bb_route_move_name`), for a failure the cause (`time`: it did not land
  in time, or fell short; `waited`: a teammate stood in the line of fire, or the
  bot's turn on a ladder did not come within 10 s; `turned-back`: it climbed back
  from a teammate on the ladder; `jumped-off`: it could not get back either), and
  whether the bot saw an enemy in the last second. The move `break` is breaking
  something, from the place before it to the one behind it.
- `blocked` is a walk that a bot found blocked and that all bots now plan
  around: its ends, how many times it was found so, for how long it is closed, and
  the class of what stood there, `world` for the map itself.
- `stuck` is a bot that stayed within 32 units for 5 s although its route led
  at least 100 units further, `pushing` when it pressed movement keys for half
  that time or more, else `standing`; the last place is the goal its route
  gave it. Bots that fight, saw an enemy in the last 5 s, wait for a retake or
  for a ladder, take a lift, plant, defuse or throw a grenade as ZBot does, and all
  in the freeze period, are not stuck. A planned throw, for which a bot stands up to
  4 s, still counts. A bot is reported once until it leaves the place.
- `crushed` is a bot killed by what moves, as a lift or a door: its feet and the
  class of what killed it.
- `moves`, at the start of a round, counts how the moves of the last one ended:
  landed of all, and the mean seconds of those that landed. Those that failed
  with `waited` never began and do not count.

A map prints at most 2,000 lines, 20,000 with `2`, then `bot_brain: log full`.
No line names a player.

[`tools/navtool`](../tools/navtool) shows the generated navigation itself. It
reads `<map>.bsp`, and `<map>.nav` for the bomb sites and spawns, and writes one
page that opens in any browser with WebGL and needs no server or network:

```sh
cmake -S tools/navtool -B build/navtool -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/navtool
build/navtool/navtool export cstrike/maps de_nuke de_nuke.nav.html --page tools/navtool/viewer.html
build/navtool/navtool export cstrike/maps de_nuke de_nuke.nav.html --page tools/navtool/viewer.html \
    --log qconsole.log --route "680 -776 -368" "648 -904 -720"
build/navtool/navtool export cstrike/maps de_nuke de_nuke.nav.json
```

- `--log` adds the places of the server log lines above, where bots were stuck,
  failed a move or found a way blocked. It may be given more than once. Lines of
  another map or another version of the map are left out, and places within 48
  units of each other are counted as one.
- `--ways` adds a map's [learned ways](#learned-ways), which bots then may take
  in the routes, in a layer of their own.
- `--audit` adds the findings of a [movement audit](#learned-ways): a
  tab-separated report whose first line is
  `bbaudit 1 <map> <crc> <recordings>`.
- `--route` adds a route between two feet positions to those between the goals.
- `--speed`, `--gravity` and `--jump` export the graph for another player. Links
  that this player cannot take are drawn dashed.
- An output name ending in `.html` gives the page and needs `--page`, the path of
  the viewer. Any other name gives the data alone, as JSON: open
  `tools/navtool/viewer.html` and drop such a file on it to see it.

The page shows the map's faces, brush entities, areas and links from above or in
3D, each in a layer of its own, between two heights. Links through a breakable
are a layer of their own, and ground that is only reached through one, by a learned
way or by lift has its own colour, as has a pit under a lift. Rides count the wait
for the lift as a round begins, and ground it then comes down to is closed. A click on an area, a link or a place shows its numbers, for a ladder
link also its ladder's box and the side it is climbed on, for a ride the lift's
stops and buttons. `1` and `2`
set the start and end of a route, which the page plans itself, and a link can be
left out to see the way around it. Water and other brushes that players go
through are see-through and do not cover the ground for that click; walls and
doors do. The address keeps the view, the layers and the ends of the route, so a
reload or a copied link returns to them. It holds the ends as places, not as
areas, whose numbers change with the generator: opened with a newer export of
the map, it shows the same route over the new areas. When it opens, the page
plans the exported routes again and warns if one costs over 1% more or less than
the library found.

The page's search has to match `NavGraph::FindPath`: a change to what a way
costs there needs the same change in `plan` in `viewer.html`. The export already
writes each link's seconds (`NavGraph::LinkSecondsFrom`), so new costs of a link
need none. It writes the models a link `breaks` and, in the list `breakables`,
the `seconds` each counts, `null` where bots do not break it; the page counts
them once for links that follow each other through the same one. The exported
routes are those of a bot that breaks things on a map where nothing is broken.
The library counts in single precision and keeps the first of two equally quick
ways, so the export writes the numbers of the search exactly and the page rounds
as the library does.

An export holds the map's geometry, which belongs to the map's author. Keep
exports to yourself; `.gitignore` leaves out `*.nav.html` and `*.nav.json`.

## In the Counter-Strike server

`cs_server` links the `botbrain` static library. The adapter in
[`src/cstrike/regamedll/bot_brain_adapter.cpp`](../src/cstrike/regamedll/bot_brain_adapter.cpp)
is the only code that sees both ReGameDLL types and the library. `cse.patch`
adds these calls to ReGameDLL:

| ReGameDLL function | Adapter call |
| --- | --- |
| `Bot_RegisterCVars` | `BotBrain_RegisterCVars` |
| `CCSBotManager::ServerActivate` | `BotBrain_ServerActivate` creates the map's world and loads the model |
| `CCSBotManager::ServerDeactivate` | `BotBrain_ServerDeactivate` destroys every brain, the world and the model |
| `CBot::ExecuteCommand` | `BotBrain_ExecuteCommand` may replace ZBot's command |
| `CBot::BotThink` | `BotBrain_SetsCommandRate` and `BotBrain_CommandDue` send learned bots' commands every 10 ms |
| `CCSBotManager::OnEvent` | `BotBrain_OnEvent` credits rewards to recorded bots, begins a round for the navigation when there is no freeze period, and logs learned bots that were crushed |

ZBot still handles joining and buying, and team play when there is no
[coordinator](#coordinator): which site to take, when to rotate, where to
camp. `cse.patch` makes ZBot buy sooner: it waited 2 s into its buy and
0.2 s between items, so a short freeze period ran out with bots still in
the buy menu; it now waits 0.5 s and 0.1 s, as players' buy binds go. The brain sees the command ZBot built and decides what to run instead. In learned mode the adapter gives it a goal from ZBot's
path as the snapshot's [intent](#intent); `cse.patch` adds read-only
accessors to `CCSBot` for it, `GetPathLength` and `GetPathIndex` (and
`GetLookYaw` and `GetLookPitch`, which earlier intents used). Commands copied
from a player with `bot_mimic` bypass the brain.

When a map starts, the adapter reads `maps/<map>.bsp` and `maps/<map>.nav`
through the game's file system for the world; a missing or stale navigation
mesh leaves the world without map data. It also reads the map's
[threats](#threats) from `maps/<map>.bbthreat` when there is one; a file built
for another version of the map or its mesh is refused, and bots run without
threats. The same goes for the [learned ways](#learned-ways) of
`maps/<map>.bbways`, which bots take unless `bot_brain_nav_ways` is 0. It also
loads the model named by the
`bot_brain_model` cvar (default `botbrain/policy.bbmodel`, relative to the game
directory, which builds stage from `src/deploy/zbot/cstrike/botbrain`), and loads it again whenever the cvar changes, restarting every
bot's brain: a server config runs after the map has started. Run
`bot_nav_analyze` once on maps without a `.nav`. When `bot_brain_model_t`
names a model too, terrorist bots play that one instead, so two policies can
play each other.

Each team of learned bots gets a [coordinator](#coordinator) on every map
with navigation data, and each learned bot hears what its team knows of
enemies through it, as players hear callouts. When the game directory holds
a coordinator model, `botbrain/coordinator.bbteam`, the coordinator leads
them too, and
`bot_brain_team` (default `1`) lets it lead them; `0` leaves team play to
ZBot. Nothing of it reaches players: it only steers bots, and it plans for
the people in a team as well, taking each to head where the model thinks
most likely, so bots go where they are not. Ten times a second the adapter tells both
coordinators where every player is. Before each learned bot's command, while
ZBot does not keep the bot, the bot's [intent](#intent) follows its own
[route](#generated-navigation) to the centre of the region the coordinator
sends it to, and once it is in that region to one of the region's hiding
spots from the navigation mesh (a sniper spot for a bot with a sniper rifle),
picked at random each time it arrives; the policy holds it as it sees fit.
ZBot is told the same, to move to the region's centre by the fastest route
and then to hide at a spot within 300 units of it, so its path, which the
intent follows where the bot brain's navigation finds no way, leads there
too. Led through ZBot's path alone, bots reached running speed a median
1.8 s after the freeze period and left their spawn (256 units) after 3.8 s,
one in ten after 7.6 s or more; led directly, after 0.5 s and 1.7 s, one in
ten after 3.4 s. ZBot keeps a bot that fights, buys, carries the bomb, plants or
defuses it, guards a loose bomb or a defuser, runs from the bomb, chases an
enemy or throws a grenade the adapter planned, and every counter-terrorist
once the bomb is down. Recordings do not show who carries the bomb, so the
coordinator would send the carrier where any terrorist goes: led, carriers
kept to the middle of de_dust2 and the bomb went down in one round in
eleven.

The coordinator also hands out the bomb's roles, which ZBot carries out as
its own bots do when they come across the bomb; led, bots seldom came
across it, and a dropped bomb lay where it fell. The terrorist bot nearest
a dropped bomb goes to pick it up, unless a person stands within 500 units
of it; it runs its own [route](#generated-navigation) to the bomb at full
speed, through jumps and ladders, the policy still looking where it looks.
Led by the policy, it ambled toward the bomb and stopped anywhere in its
region; moved by ZBot, it took over half a minute in rounds that then ran
out with terrorists alive. A bot keeps its
role while it lives and the bomb lies where it is; handed to whichever bot
was nearest at the time, the role passed to and fro and no bomb was picked
up. The counter-terrorist bot nearest a dropped bomb its team has seen,
within 60 degrees of where one of them looks and in its line of sight,
guards it, and once the bomb is planted every terrorist bot guards it. A
bot with a role is not led. The library decides the roles
(`bb_coordinator_bomb_role`) from where the round state says the bomb
lies; the game only carries them out.

Players take a site once time runs short. With 45 s or less of the round
left, the bomb not down and a live terrorist carrying it
(`BB_PLAYER_HAS_BOMB`, which the adapter sets from `m_bHasC4`), a terrorist
coordinator executes (`bb_coordinator_execute`): every terrorist bot that
does not fight or have a bomb role, the carrier too, goes to the bomb site
the carrier was nearest by walking when the execute began, ahead of the
coordinator's plan and of backing up teammates; the carrier plants once it
is in the zone, and the others hold one of the site's hiding spots. Without
it, and with the fetcher moved by ZBot, time ran out with terrorists alive
in 6 of 38 rounds of learned bots on de_dust2; with both, in 3 of 42, and
the bomb went down in 18 of them rather than 14.

Counter-terrorists rotate to a site that is hit. When the team saw or heard
two or more enemies within 1000 units' walk of a bomb site in the last 5 s,
and the bomb is not down, a counter-terrorist coordinator sends its bots
that are farther from it there (`bb_coordinator_rotate`), all but the
player nearest the other site while three or more live, until 20 s after
the last such callout. They go as the terrorists execute, the same way.

Players regroup before a retake rather than walk in one at a time. Once the
bomb is down where a counter-terrorist bot knows it to be, a bot within
1000 units of it stops and watches while fewer than two of its team (or all
of them, if fewer live) stand within 1300 (`bb_coordinator_retake`), for at
most 10 s, and not when the time left is short of the walk in at 250 units
a second, the defuse and 4 s for a fight. ZBot still leads the retake
itself. Over 20 planted rounds bots waited 7 times and defused 3 bombs,
against 5 of 48 before: too few to tell apart.

Players back each other up: when one fights, a teammate nearby moves up to
help, and when one falls, a teammate trades the killer. The coordinator
notes where a player of its team fires and where one dies, and for 4 s sends
the two nearest of its bots within 1200 units (and 250 units of height) that
are not fighting themselves there, each to the nearest place it is wanted,
and none already within 200 units (`bb_coordinator_support`). The adapter
leads a bot sent there before the coordinator's plan, its lookout on the
enemy its team called; ZBot keeps its way to the region. Before it,
terrorists won 22 of 28 rounds of learned bots on de_dust2, nearly all by
killing every counter-terrorist; with it (and the lookout, and in 27 of them
hurrying), 22 of 43.

The `bot_brain` server cvar selects the mode:

| Value | Behaviour |
| --- | --- |
| `0` (default) | The library is not called. |
| `1` | Every bot's command goes through the pass-through policy. |
| `2` | Every bot runs the learned policy. Without a model or map data the server says so once per map and bots keep ZBot's commands. |

Learned bots send a command every 10 ms, as a player's client at 100 frames
a second does. ZBot sends one every 1/30 s from the frame that thinks, so on
a server running 10 ms frames its bots sent one every 40 ms. `cse.patch`
skips ZBot's own command for a bot the policy runs and asks the adapter
(`BotBrain_CommandDue`) each frame instead, which keeps a clock of 10 ms
steps per bot; a server that cannot keep up sends one each frame, and a bot
whose clock falls a whole step behind starts it again. The policy decides
every 1/32 s on a clock of its own and moves the view by its decision's
rates in between; it had decided every 36 ms (a median), and now every
31.4 ms.

A learned bot owns its view: the adapter keeps the angles of its last command
and gives them to the policy, so ZBot's look updates between commands are
discarded, and writes them to `pev->v_angle` so the player model, the movement
code and weapon fire follow the policy. After a death or a teleport (a round
restart moves survivors to the spawns) the policy starts again from the view
the game gave the bot; after a teleport the adapter also calls
`bb_bot_forget`, so the bot keeps nothing it saw or decided before, as
training episodes end there too. ZBot still chooses when to join and buy, and switches
weapons outside the cases below.
In the freeze period bots turn but cannot move, as players in demos do.

The adapter keeps some of ZBot's judgement over the policy:

- **Fire.** A learned bot fires only with an enemy in its line of sight now
  or in the last half second, or through a wall where it lost one (the
  library holds fire otherwise; see [the policy](#learned-policy)), and never
  while ZBot sees a teammate in the line of fire. Players in the demos fire
  now and then with no enemy in sight, which in a bot looks like shooting at
  walls and hits teammates. Waiting for the enemy ZBot engages instead held
  bots for ZBot's reaction time, and bots whose ZBot engaged another enemy
  stared at theirs without firing. The second attack button is ZBot's, since
  players press it to zoom, fit a silencer or stab, and the policy cannot
  tell those apart; a bot with a sniper rifle fires when ZBot does, zoomed for
  the range and on target, and a grenade flies when the bot throws it (see
  Grenades).
- **Sniper scope.** ZBot scopes only while its own view rests, and the
  policy moves the view, so learned bots held angles unscoped and ZBot
  scoped them out whenever they turned. Outside ZBot's fights the adapter
  works the scope itself: a bot with a sniper rifle scopes in 0.2 to 0.6 s
  after it stands or creeps (under 100 units a second) while turning under
  90° a second, if it looks further than 300 units, taking the second zoom
  past 1500 units as ZBot does, and scopes out after moving faster for
  0.4 s, or 1.2 s with an enemy seen in the last 5 s. In de_dust2 demos, AWP holders
  with no enemy about were scoped (counting their second attack presses)
  58 per cent of the time standing still and 17 running; with an enemy
  known but out of sight, 78 per cent standing still and 42 at 100 to 160
  units a second. Learned bots had been scoped 1 per cent of the time
  standing still with no enemy about; in a game on de_dust2 with sniper
  rifles only, they were 65 per cent standing still and 4 running.
- **Bomb.** While a bot plants or defuses, ZBot runs its whole command:
  both hold a button while standing still. A learned bot carrying the bomb
  inside a bomb zone, with no enemy seen for 2 s (or under 10 s of the round
  left), starts to plant: ZBot plants only at the spot its path ends, and a
  carrier the policy took into the zone elsewhere jumped about there until
  the round ran out; in games on de_dust2 bots started about one plant a
  round this way. On its way to defuse, a bot never reloads: the policy
  reloads now and then as players do, and a reload begun at the bomb kept
  the bot from defusing. A reload already under way within 200 units of the
  bomb is cut short by drawing the knife. A counter-terrorist sent to defuse
  that cannot reach the bomb at 250 units a second and defuse it (5 s with
  a kit, 10 without) before it blows runs from it instead, as players save
  themselves.
- **Grenades.** ZBot buys a grenade one round in three and throws it along
  its path once the part of the round it guesses is safe is over; players buy
  them whenever they can and throw them where enemies are.
  [`bot_brain_grenades.cpp`](../src/cstrike/regamedll/bot_brain_grenades.cpp)
  gives learned bots that game sense. A bot with a primary weapon, or money
  for one later, buys its grenades 2 s into the round: a terrorist a flash,
  a smoke, an explosive and a flash, a counter-terrorist an explosive, a flash,
  a smoke and a flash, as far as its money goes. Twice a second a bot with no
  enemy in sight considers a throw:
  - at an enemy it saw 0.5 to 4 s ago, 350 to 1300 units away and now out
    of sight, unless a teammate threw at that spot in the last 3 s: a flash
    bursting within 450 units of the enemy's eyes, in their sight and out of
    the thrower's and of every teammate's within 1000 units, or, at an
    enemy with 60 health or less or with no flash, an explosive bursting
    within 120 units of the enemy and 300 of every teammate;
  - a smoke on the floor below a [threat](#threats) place holding a quarter
    or more of its area's first sightings, 500 to 1800 units away and in
    sight, within 150 units, when an enemy was seen in the last 6 s or a
    terrorist stands where enemies show up twice a minute or more before
    the bomb is down, and no teammate smoked that place in the last 18 s;
  - once a round, after 5 s with no enemy in sight where enemies show up
    once a minute or more, ahead at a threat place holding a quarter or
    more of the first sightings there, 350 to 1300 units away, that no
    teammate threw at in the last 15 s: a flash bursting at its heads'
    height, as above, or else an explosive at their bodies'.

  The throw is the view whose flight, simulated with the game's throw speed,
  gravity, bounces and hops along the floor, bursts nearest the spot: a sweep
  of pitches toward it, then nearby views. Traces pass through sky, in which
  a real grenade stalls, so a flight entering sky is no throw. The flight
  carries the thrower's velocity, as the game's does, and the policy keeps
  moving the bot: players stood a quarter of the time they held a grenade
  and ran two fifths of it, while bots that stood to throw stood four
  fifths. The bot takes the grenade out, turns to the view, closing the gap
  by a factor of e every 0.15 s, and pulls the pin; with the pin out it aims
  again every 0.1 s from where it has moved, for a burst within 100 units of
  the planned one, and lets go once its view would burst within 50 units of
  the best of those. It gives up after 4 s, after 0.5 s with no such throw,
  as when it walks into sight of where its flash would go off, or once it
  sees an enemy or runs from the bomb: waiting to come within 0.5° of an aim that moved with it,
  bots gave up two throws in five, and three flashes in five. ZBot's own
  aim, which the policy's turned the view from, let it go off its spot by up
  to 170°, and ZBot put a grenade it had not chosen away at once while it
  hunted (`cse.patch` lets it keep one the adapter planned). ZBot takes a
  grenade out in the early part of the round; a learned bot puts it away.
- **Knife.** Players hold their knife about half the time where enemies
  seldom show up (under one first sighting in two minutes there), one time in
  ten where they show up four or more times a minute and almost never once
  they know of an enemy; ZBot takes its knife, or a grenade, for the first 15
  to 20 s of a round wherever it is. A learned bot that has seen no enemy for
  5 s takes its knife where the map's [threats](#threats) give under two first
  sightings a minute both where it stands and at its goal, and its gun back
  where they give four or more or once it sees an enemy. ZBot leaves that
  choice alone (`cse.patch` adds `CCSBot::HoldEquipped`). On de_dust2 bots
  with no enemy about then held their knife 13 per cent of the time (players
  17.5), 44 per cent where enemies seldom show up (players 48). Requiring
  a goal over 400 units away as well kept it out less than half as often,
  and thresholds of one and three two thirds as often.
- **Leaving the bomb.** ZBot runs from a bomb about to blow 6.6 s before it
  does; learned bots, covering about half the ground in that time, died in
  the blast, which reaches about 1750 units. Learned terrorists set off 15 s
  before, and while running from the bomb a bot moves as ZBot moves it, knife
  out, still looking where the policy looks.
- **Blocked bots.** A bot that presses movement keys yet stays below 20
  units/s for 0.3 s, mostly against a teammate, moves as ZBot moves it until it
  runs freely again, for at least half a second; it keeps looking where the
  policy looks. Players in the demos are rarely blocked, so the policy never
  learned to step aside. A bot moving toward a teammate within 80 units
  whose body overlaps its line of movement bends its movement away from
  them, the more the closer they are, at the same speed, as players step
  around a teammate before they reach them. With `bot_brain_nav_blocks 1` the
  adapter also tells the bot's route what each command pushes toward: where the
  bot hardly moves it traces its hull 16 units along its keys, and takes players
  and hostages for people, a brush under way for moving and all else for the map.
  When the route says that the bot is stuck, the bot moves along the route's new
  way for at least 1 s, also while the policy still looks at what is in the old
  one, and what a second bot found blocked all learned bots plan around. With
  `0`, the default, each bot only frees itself as above: with ten bots on
  de_nuke and de_prodigy, bots got stuck pushing 0.82 times a round with it (38
  rounds) and 0.94 times without (36 rounds), no more apart than two equal runs,
  and no two bots found the same walk blocked. Those bots seldom push along their
  way: the 13 that got stuck in another run on de_prodigy pressed keys more than
  45 degrees off it for most of that time, so what stopped them was not on their
  route.
- **Stalled bots.** A bot that stands still, pressing nothing, for 1 s while
  its goal is more than 400 units away moves as a blocked bot does, for at
  least 1 s. A player
  who stays put has their goal at their feet, since it is where they are six
  seconds later; ZBot's goal stays ahead of a bot that stops, and the policy,
  never shown that, could stand there for good. After 3 s, bots stood a
  median 2.2 s in each such pause early in the round, which read as idle.
  Nearer its goal, a bot that
  stands for 4 s while ZBot, not attacking, would walk on along a path ending
  more than 100 units away moves as ZBot moves it for at least 2 s; a
  counter-terrorist looking for or going to defuse the bomb waits 1.5 s.
  Such bots had stood at hiding spots and short paths for 10 to 20 s with no
  enemy about, and some sent to defuse let the clock run. On de_dust2 spells
  of 10 s or more standing with no enemy about fell from 0.14 to 0.01 a
  minute (players 0.16, mostly holding an angle). In the first 8 s after the
  freeze period a bot with its goal far away waits only 0.2 s and is then
  moved on for 1.5 s: players run out of their spawn, while the policy, shown
  players who stood there buying, stood a median 1.8 s first. A stalled bot
  with a route moves along it, toward its next point, rather than as ZBot
  moves it, since its goal lies on the route, until it stands 0.3 s doing
  so: then ZBot, which gets unstuck, moves it. With 1.5 s pauses, 0.5 s
  moves on and moves along the route however blocked, bots on de_dust2 stood
  5.4 to 6.4% of live time pressing nothing with no fight, hold, task or
  wait to explain it, and 82 to 155 bot-seconds in 20 game minutes in spells
  of 2 s or more, one of them 9 s pushing into a wall; with these numbers
  and routes that plan around a failed jump, 4.1% and 36.
- **The last stretch.** On the last 600 units of a path to plant the bomb it
  carries, or to defuse, a bot moves as ZBot moves it, still looking where the
  policy looks. ZBot plants only inside the bomb zone and defuses only beside
  the bomb, while the policy picks its own spot in its goal's region and can
  stop short of either. A counter-terrorist on its way to defuse moves as ZBot
  moves it all the way once the bomb's time left is under the time to cover
  its path at 140 units/s (the pace of learned bots on their way to a goal),
  defuse and fight for 3 s.
- **Paths.** With `bot_brain_nav 1` (the default) a bot finds its way to the
  end of ZBot's path over the [generated navigation](#generated-navigation),
  planned for the server's gravity and the bot's speed, and the route steers
  it through jumps, gaps, drops and ladders and ducks it where standing does
  not fit; ZBot's path, which no longer leads the bot, is kept alive. Where
  the generated navigation has no way, or with `bot_brain_nav 0`, the bot
  follows ZBot's path: ZBot gives up a path when its bot enters no new
  navigation area for five seconds and plans afresh, and a bot within 192
  units of its path keeps it, since players pause on their way to check
  corners. A led bot's way runs to the coordinator's destination itself. When
  there is none at two commands in a row, the bot goes to the end of ZBot's path
  and looks for one again after a second, or once it is sent elsewhere, but not
  while its route moves it.
- **Breakables.** With `bot_brain_nav_break 1` (the default) learned bots break
  vent grates, windows and crates where that is quicker; with `0` they only use
  the ways that others opened. Each frame that a learned bot runs in, the adapter
  tells the world how the map's breakables are. While a route breaks something it
  has the bot, before the policy, the lookout, planned throws and ZBot's own
  shots at breakables: the bot turns to it as it turns to a lookout's point,
  fires its gun, and takes the knife where that reaches and the gun is a sniper
  rifle or its magazine is empty. It does not fire with a teammate in the line of fire, also not at one
  behind the breakable. A bot that attacks, saw an enemy in the last second, was
  hit in the last 3 s, plants, defuses or throws breaks nothing meanwhile, and
  neither does one that waits for its team before a retake, which is decided
  before the route is updated, so that it does not open the site alone. One that
  runs from the bomb breaks its way out whoever shoots at it, and drops a throw it
  had planned.
- **Ladders.** With `bot_brain_nav_ladders 1` (the default) learned bots take
  turns on ladders; with `0` they climb into each other. Each frame that a learned
  bot runs in, the adapter tells the world where all players are. While a bot waits
  for its turn its route has it, before the policy, the bomb's fetcher and planned
  throws: it stands at its place, steps around teammates on the way there, looks
  around with the lookout and does not hurry. A bot that plants, defuses or runs
  from the bomb waits for nobody. One that ZBot runs outright does not ask for a
  turn.
- **Lifts.** With `bot_brain_nav_ride 1` learned bots take the lifts of cs_siege's
  kind; with `0` they only keep from under them. The adapter tells the world where
  the lifts are together with the breakables. While a route takes a lift it has the
  bot, before the policy, ZBot's tasks, planned throws and a wait before a retake.
  Its `BB_BUTTON_USE` becomes the use key, but not while a hostage is in view in
  front of the bot, which would hear it instead, and a bot that hostages follow
  takes no lift, as they would stay behind. ZBot, whose mesh has no lifts, still
  picks where bots go; on cs_siege its goals and the ways between the objectives
  and spawns are quicker on foot. The cvar is `0` by default, as rides were to be
  proven by 20 of them within 60 rounds of cs_siege, and in 47 rounds there with
  `1` no bot took the lift. What is known comes from two altered copies of the
  map, with the terrorists' spawns at one end of the lift and a bomb site at the other.
  There all 23 rides in 22 rounds landed, after 13.4 s on average and 20.1 s at most,
  and nobody was crushed. When somebody else sends the lift off just as a bot steps on or off, the bot can still be caught
  across its edge for a moment.
- **Angles.** Players moving through places nobody has cleared keep their
  crosshair where enemies would show up; the policy, left to itself, looked
  at walls. With `bot_brain_lookout 1` (the default) a bot that has seen no
  enemy for a second, does not fight, climb or throw, has no knife out and
  looks at a wall within 250 units turns toward the point its route's lookout
  (`bb_route_lookout`) picks, from where it last looked, at eight times the
  angle left each second (20 to 540 degrees a second), so it flicks toward an
  angle and settles on it, and then the policy looks again; its movement
  keeps its direction. The lookout
  scores, of what the bot can see within 3000 units, where its team called
  enemies in the last 10 s, and the [threat](#threats) places of the area it
  stands in and of the areas 250, 500 and 800 units ahead on its way (counting
  0.8, 0.6 and 0.4 as much), by their share of first sightings and how often
  enemies are first seen there (fully from two a minute). A place a teammate
  within 700 units sees counts 0.3 as much, one the bot has looked at for 1 s
  moving or 3 s standing counts 0.2 as much for 6 s, and a running bot does
  not look more than 110 degrees from where it runs; it changes place only
  for one that scores 1.3 times as much. Where nothing scores enough the
  policy looks. Turning bots to the lookout's point whenever no enemy was in
  sight made them worse at it than the policy: as an enemy came into a bot's
  line of sight after a second or more out of it, the crosshair was a median
  11.1 degrees off rather than 8.3. Turned only from walls, one sighting in
  15 was over 90 degrees off rather than one in 11, with a median of 8.4
  degrees rather than 7.4 (about 400 sightings each).
- **Hurrying.** Players crossing quiet parts of the map run; they walk, stop
  and check only where enemies are expected. Travelling with no enemy seen
  for 5 s and its way's end over 400 units off, bots ran at full speed 31 per
  cent of the time and stood or crept 24 per cent. A bot that has seen no
  enemy for 3 s, does not fight, has over 600 units of its way left and whose
  threats say enemies are first seen fewer than eight times a minute where it
  stands and at its goal (on de_dust2, all but the busiest fifth of the
  ground bots travel) runs along its route when the policy presses no key,
  and stalls only 0.6 s before it is moved on. Travelling, bots now run at full speed 38 per cent
  of the time and stand 19 per cent; hurrying, 47 and 12. A hurrying bot
  also runs along its route when the policy's keys move it more than 45
  degrees off the route's way, and neither jumps nor ducks unless its route
  does: Counter-Strike slows a player for a moment after each jump, and
  hurrying bots spent 16 per cent of the time in the air or slowed by a
  landing, 4 ducked and 23 turning or picking up speed. With
  both, they ran at full speed 60 per cent of the time hurrying, against 56.
  The rule once also ran a bot the policy walked at full speed, and away
  from fights bots walked 10 per cent of the time against players' 15 and
  ran at rifle speed 17 against 7. Keeping the policy's walks, they walk 13
  per cent of the time, and a classifier told their two-second windows
  from players' with an AUC of 0.81 rather than 0.83 over seven games each
  of the deployed policy; the games ran 17 rounds in 20 minutes rather
  than 19.

`bot_brain_temperature` (default `1`) divides the model's view rate,
movement key and walk logits before every draw; buttons are always drawn as
the model learned, since a lower temperature made bots stop firing and
crouching. At `1` a bot draws as the model learned; lower values favour the
model's likelier choices, so a bot acts less often on a rare draw. Changing it
restarts every bot's brain. Keep it at `1`: with the first models, trained
without an intent, standing still was the likeliest choice in most situations,
and at `0.5` bots stood still; with the intent, `0.7` cut short strafes and
view jitter but made movement so regular that a classifier told bots from
players more easily.

`bot_brain_onset` (default `0.6`) scales how often a learned bot starts to
turn its view or to press a movement key after a decision that held it still,
while no enemy is in sight; `1` starts as the model learned. Live bots drift
into situations their players rarely met and start to act there far more
often than players, though their turns and key presses then last as long as
players'. The model is calibrated (on players' situations it predicts their
rates), so a lower temperature does not help. On de_dust2, bots at `1` turned
in 61% of decisions against players' 42% and changed movement keys half as
often again; at `0.6` they turned in 45% and changed keys 0.13 times a
decision against players' 0.10, and a classifier told them from players
least well. At `0.4` they stood still too long. Changing it restarts every
bot's brain.

`bot_brain_pace` (default `1`) is the share of six seconds of running that a
learned bot's goal leads it along ZBot's path. Players cover less than half
that distance in six seconds, stopping and checking corners on the way:
their goal's route distance has a median of 233 units on de_dust2, against
1,008 for bots led a full run ahead. A lower pace leads bots a shorter way
ahead.

`bot_brain_rollout` (empty by default) records every decision of the learned
bots, with what came of it, for [learning from play](#learning-from-play):
each map writes `<value><map>-<n>.bbroll`, the value being a path prefix.
While it records, the adapter credits each bot's decisions with rewards from
the game's events and tells the library which parts of the command ZBot
replaced: all of it while ZBot runs the bot, all but the movement keys while
the bot carries out a grenade throw, the movement keys while ZBot moves the
bot or the freeze period holds it, fire while a sniper rifle or grenade is
out or a teammate stands in the line of fire. Changing it restarts every
bot's brain. Besides kills, damage and rounds, a recorded bot earns for
where it looks as an enemy comes into view after none was for a second:
0.15 of a kill looking at the enemy's eyes, nothing 45 degrees off and
-0.15 at 90 or more (`RewardCrosshair`). Players hold their crosshair
where enemies appear; turning bots toward the lookout's angles by rule made
their placement worse, so self-play learns it instead.
Resumed from the deployed policy for 22 iterations on four maps, bots
placed the crosshair over 90 degrees off at 10.7 per cent of first sights
rather than 13.4, with a median of 10.2 degrees rather than 12.4 (pooled
over iterations 13 to 22, about 3,800 sights). Iteration 22 won 60 per cent
of rounds against the policy it started from, and the detector told it
from players no better than before.

With no enemy about, players flick to a new angle and stop, where bots
panned: the largest tenth of their turns swept 52 degrees, bots' 98 to 106.
Rules that cut such turns short made bots look for enemies worse, so a
recorded bot with no enemy known also pays 0.0015 of a kill for every
degree a turn sweeps one way past 60 (`PanFreeDegrees`), a turn lasting
until a decision holds the view still or turns it back. Resumed from the
deployed policy for 20 iterations on four maps, the largest tenth of bots'
quiet turns swept 52 to 55 degrees, the fastest turns fell from 3.5 to 1.3
per cent of quiet decisions (players 1.6), first sights over 90 degrees off
from 8.7 to 7.4 per cent (2,523 sights on de_dust2), and the policy won 54
per cent of rounds against the one it started from. The detector told it
from players as well as before (AUC 0.77 to 0.82): its view now pitches a
little more than before, 68 per cent of quiet decisions still rather than
70 (players 72).

The rules that move a bot are what a spectator sees most: two-second windows
in which a rule moved the bot told it from players with an AUC of 0.90,
against 0.82 for windows the policy moved alone. Two self-play costs ask the
policy to need them less. A hurrying bot whose keys the rules set right keeps
them as the policy's in its rollout and pays 0.05 of a kill for each second
they were set right (`CorrectionCostPerSecond`), and a stalled bot pays 0.1
of a kill (`StallCost`) each time ZBot has to move it on. In 20 iterations
each at the default policy rate neither cost changed how often the rules
stepped in, since the policy moved little: one PPO step in a thousand was
clipped. The runs still played better: resumed from the deployed policy, 40
iterations with both costs won 64 per cent of 118 rounds against it on four
maps, and the detector told it from players as well as before (AUC 0.82
against 0.82, four games each on de_dust2), with first sights over 90
degrees off 9.2 per cent against 9.8.

The policy learned from players who buy the AK-47, the M4A1 and sometimes the
AWP. `cstrike/botbrain/BotProfile.db` holds ZBot profiles that buy those, so
bots hold the weapons the policy saw. Select it with a
`cstrike/BotPackList.db` that lists only this file:

```
"botbrain/BotProfile.db"
```

ZBot reads the profiles named there whenever a map starts, in place of
`bot_profile_db`. That setting cannot select the file on a dedicated server:
ReGameDLL registers bot settings only after `game_init.cfg` has run, so neither
that file nor the command line can set them before the first map. Keep bots off
the weapon classes the policy never saw in `cstrike/server.cfg`:

```
bot_allow_sub_machine_guns 0
bot_allow_shotguns 0
bot_allow_machine_guns 0
```

Bots on a dedicated server additionally need `bot_enable 1` in
`cstrike/game_init.cfg`; with `bot_join_after_player 1` (the default) they wait
for a human player.

## Training data from demos

`tools/demo2snap` turns a Half-Life demo (demo protocol 5, network protocol 48,
or 47 from early Steam servers) into a stream of the same snapshots the server
adapter builds, so policies can be trained and evaluated offline. Older WON
protocols (43 to 46) are not read. It is a standalone CMake project, separate
from the runtime build; its demo code lives in `src/botbrain/demo/` and is
never linked into `cs_server`.

```sh
cmake -S tools/demo2snap -B build/demo2snap -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/demo2snap
build/demo2snap/demo2snap match.dem match.bbsnap
build/demo2snap/demo2snap --dump match.bbsnap 20
```

The converter follows the client's own decoding: delta descriptions from the
server, baselines, packet entities with their 64-frame delta history,
clientdata, and the game's HUD messages. Any message it cannot follow stops the
conversion with the frame and byte where the stream was lost.

One snapshot is written for every playback frame whose server message carried
packet entities. Its contents:

| Field | Source |
| --- | --- |
| `time` | The latest `svc_time`, the server's time since map start. |
| Players | Player entities in that packet, plus players the scoreboard marks dead (no position) whom the packet left out. Live players outside the recorder's potential visibility are absent. |
| Origin, view, ducking, ladder | Entity origin and angles (view pitch is `-3 ×` the entity pitch), `usehull`, `movetype`. |
| Velocity | Finite difference of origins over server time. Zero for the first sample after a gap over 0.25 s (out of view, lost packets) and after a jump larger than 2000 units/s. |
| Team, alive | `TeamInfo` and the dead flag of `ScoreAttrib`. |
| Weapon | The player weapon model (`models/p_<name>.mdl`) mapped to a weapon id. |
| Health, armor, clip | Known only for the recorder; `-1` for other players. |
| Recorder | Origin, velocity, punch angles, ground and water from the demo frame's predicted values, which the recorder saw and acted on; ducking (`FL_DUCKING`, as for bots), health and dead flag from the packet's clientdata; view angles from its previous command (below); `Battery` and `CurWeapon`. |
| Commands | The recorder's previous command and its response (below). `fallback` is not stored. |
| Round | `BB_ROUND_BOMB_PLANTED` from `BombDrop`, cleared by `ResetHUD` and `RoundTime` (spectators get no `ResetHUD`; the game sets the timer as a round restarts, as its freeze period ends and for a player who joins); time remaining from `RoundTime`. The freeze period is not detected. |

### Recorder commands

The client creates a frame's command before it reads that frame's messages,
and a demo frame stores the command of the client frame before it. So the
command stored with a message was made without seeing it, and the reply to the
message is stored by a later demo frame. Every snapshot therefore carries two
commands, found by client frame number (the demo frame header's `frame`):

- **Previous**: the latest command created no later than the frame that read
  the message. This is what a bot knows as its own last command.
- **Response**: the first command created after that frame, the recorder's
  reaction. Clients usually run more frames than they receive packets, and
  frames without a packet are not recorded, so the response is often a few
  frames late.

Each command is stored with its frame offset and the demo clock of the frame
that stored it (one client frame after the command was made), so training can
turn view changes into rates and skip long gaps.

Snapshots before a break in frame numbers (a new demo segment) or at the end
of the demo may have no response.

HLTV and spectator recordings have no recorder: `self` is `0xFFFFFFFF`, both
commands are unknown and the file header carries the spectator flag. Demos whose
recording did not stop cleanly have no directory and are rejected.

### Snapshot file

A `.bbsnap` file is little-endian with fixed-size records, written and read by
`src/botbrain/demo/snapshot_file.h`:

| Record | Bytes | Layout |
| --- | --- | --- |
| Header | 132 | `"BBSNAP\0\0"`, u32 version (4), u32 header size, char[64] map, char[32] game directory, i32 network protocol, i32 recorder entity (0 for spectators), u32 max clients, u32 flags (bit 0: spectator recording), u32 map CRC (0 when the demo has none) |
| Frame | 100 | f32 time, u32 client frame, u32 player count, u32 self index, u32 round flags, f32 time remaining, u32 command flags (bit 0: previous known, bit 1: response known), i32 previous frame offset, i32 response frame offset, f32 previous demo time, f32 response demo time, previous command, response command |
| Command | 28 | f32[3] view angles, f32 forward, side and up move, u16 buttons, u8 impulse, u8 msec |
| Player | 76 | i32 entity index, i32 team, u32 flags, f32[3] origin, velocity, view angles and punch angles, f32 health, f32 armor, i32 weapon id, i32 clip |

Each frame record is followed by its player records.

### Observations and actions

[`features.h`](../src/botbrain/features.h) defines what a learned policy sees
and does; training data and live bots use the same code. A bot decides every
`DecisionSeconds` (1/32 s) and holds its decision in between.

An `Observer` turns a snapshot into 434 features, each rounded to half
precision, in this order:

| Block | Features |
| --- | --- |
| Self (53) | Velocity in view axes and speed, ground, duck, ladder and water flags, health, armor, team, weapon id one-hot, clip fraction, pitch, yaw sine and cosine, punch, position in the map's bounds |
| Round (2) | Bomb planted, time remaining |
| Previous decision (18) | Whether there is one, the time since it, its view rates, movement keys, walk and buttons, and how long it had held its forward and side keys, fire, crouch and turning direction (seconds, up to 4) |
| Geometry (42) | 16 horizontal rays at eye and at waist height (fraction of 1024 units), floor and ceiling distance, and how far the floor drops one step ahead in 8 directions |
| Navigation (33) | Whether the player stands on a navigation area; for each goal (two objectives, the terrorist spawn, the counter-terrorist spawn) the walking distance, the direction and height of the next area on the route, and the straight vector to the goal |
| Intent (9) | Whether the player is in its goal's region, and the route to that region as for an objective |
| Players (9 × 28) | Five enemy and four teammate slots: present, visible, in view, age, position and distance, aim error (coarse and fine), velocity, which way they face, ducking, weapon category |
| Threats (25) | How often players standing here first see enemies (per minute, over 10), then for each of three places they first saw them: its share, aim error (coarse and fine), distance and height, and whether a sight line reaches it now. Zero without [threats](#threats) for the map |

Objectives are the bomb sites on bomb maps, the rescue zone and the hostages on
hostage maps, and the VIP or escape zones otherwise.

Others are first filtered by the server's potential visibility from the
player's view origin, so a live bot sees no more than a demo recorder was
sent. An enemy is visible when a sight line reaches its head, chest or knees,
and in view when it is also within 50° horizontally and 40° vertically of the
view direction. Enemies last seen in view are remembered where they were seen
for 5 seconds, and dead players are forgotten. A bot also remembers enemies
its team [calls out](#coordinator), at the middle of the navigation area
named and half a second old, unless it saw them itself since; demos carry no
callouts, but players act on them, and these features show such an enemy as
they show one the player saw. Velocities of others are
estimated from their observed positions on both sides, because the server
does not send them. The enemy the player fights comes first while visible
and for half a second after it last was: the enemy in view nearest the
crosshair once there is none. Then come enemies in view, then by aim error,
then remembered by age; teammates by distance. Ordered by aim error alone,
bots swung from the enemy they shot at to another passing closer to their
crosshair, as an aimbot does.

### Intent

Players move with a purpose the demos do not record, and a policy that only
copies their input cannot tell where to go: it wanders. The snapshot's
`intent` gives it a **goal**, a place the bot means to be in about six seconds
(`BB_INTENT_GOAL_SECONDS`), as a feet position. The policy does not see the
point itself but the [region](#regions) around it: whether it is there, and
the route there. Everything else is the policy's own: the line it takes, the
spot in the region it goes to, which angles it checks and where it holds its
crosshair, whom it fights and how it aims. A goal in the bot's own region
holds it there, and it chooses where to stand and look.

Training data takes the goal from what the recorder went on to do: where its
feet were six seconds later, or where its stretch of life without a gap ended
(its death, the round's end) if that was sooner. The server takes it from
team play: the point `bot_brain_pace` of six seconds of running (the bot's
`maxspeed`) along the bot's way from the bot's place on it, or the way's end
if that is nearer. The way leads to where the team's
[coordinator](#coordinator) sends the bot, over the bot's
[route](#generated-navigation), or, where ZBot keeps the bot or there is no
coordinator, to the end of ZBot's current path (its route, or ZBot's path
itself); without either, the goal is the bot's own feet (after a second's
grace, while ZBot plans its next path). The coordinator, or ZBot without one,
chooses which site to take, when to rotate and where to camp; ZBot's look
does not reach the bot.

### Regions

The world splits a map's navigation mesh into regions of about 448 units
across, each roughly a tactical place: a bomb site, a corridor, a choke
point. It clusters the areas' centres with k-means, each area weighing its
floor space and heights counting four times, from centres spread by
farthest-point seeding, so the same mesh always gives the same regions in the
server and in training data. de_dust2 has 37. A region's point is the centre
of its most central area, and the world keeps the walking distances to each
region.

### Threats

Players hold their crosshair where enemies are expected: a doorway, the end
of a corridor, the corner an enemy comes round. A policy that sees only walls
and routes has to learn every map's angles from where it stands; the threat
map tells it. For each team and navigation area it keeps the places players
standing there first saw an enemy: when an enemy came into their line of
sight after at least a second out of it (`ThreatReappearSeconds`), or for the
first time in a life. Enemies are grouped by the [region](#regions) they stood
in, and the three likeliest regions are kept with their share of the first
sightings and the mean position of those enemies' eyes, with how many first
sightings a minute spent there brought. Areas with fewer than 12 first
sightings (`MinThreatSightings`) take their region's, and have none when the
region has fewer too.

`demo2snap --threats` builds a map's threats from its recordings and writes a
`.bbthreat` file next to the map:

```sh
build/demo2snap/demo2snap --threats maps/ maps/de_dust2.bbthreat recordings/*.bbsnap
```

Recordings of another map or map version are skipped. It refuses maps with
fewer than 20 recordings (`MinThreatRecordings`): a recording that made up
much of its map's threats would show a policy where that very recorder met
enemies. `--train` reads `<map>.bbthreat` from the maps directory when it is
there, and the server reads it from `maps/`. 860 de_dust2 recordings give
71,000 first sightings, about five per minute alive.

A threat file ("BBTHREAT", version 1) is little-endian: a 64-byte header with
the magic, the version, the map CRC, the number of navigation areas, the
places per area (3) and the number of recordings, then one cell per area for
terrorists and then for counter-terrorists. A cell is an f32 rate, then for
each place an f32 share (0 for an empty place) and the f32 x, y and z of its
point. Files for another map CRC or area count, of the wrong size, or holding
shares outside 0 to 1 or values that are not finite are refused.

An **action** is a yaw and pitch rate (degrees per second) held until the next
decision, the forward and side keys (back, none, forward), walk, and six
buttons (attack, attack2, jump, duck, reload, use). For training, rates are
classified into 37 bins whose edges grow from 2 to 2400 °/s; `CommandFor`
turns an action back into a command with the move values a bot sends.

Any change to what the observer computes or to the action encoding must raise
`FeatureVersion`.

### Learned ways

The generator tries jumps in a few directions from places 16 units apart. People
know better ones: over a corner, off a ledge at an angle, into the pit of
de_train. `navtool audit` finds them in recordings and writes a `.bbways` file:

```sh
build/navtool/navtool audit maps/ de_dust2 recordings/*.bbsnap \
    --ways maps/de_dust2.bbways --report de_dust2.tsv
```

It follows every player a recording shows from where the player leaves the graph's
ground to where it is back on it, and compares the time that took with the time
over the graph. Moves that are over a second quicker are grouped by their two
ends, 48 units around, and sorted: `move` is a walk, fall or jump, and the others
are only reported: `ladder`; `ground`, where people stand and the graph has
nothing; `fall`, one that hurts, which on a server begins at a landing speed of 500
units a second, 156 units down; `through` a brush, as a broken window; and
`assisted`, higher or longer than one player jumps. A `move` that three people in
two recordings made is tried by the simulated player (`CheckWay`): it begins
standing and running from eight directions, 40 units from the start of the run-up
and at the edge of the place where a bot may set off, at 250 units a second and at
the slowest speed the way is given, and has to land unhurt every time. It has to do
so with 10 ms a frame and, from nearby, with 12, 16 and 20 ms, as servers have
them: with longer frames a bot jumps later. So support
only says where to look; what goes into the file is what a bot repeats. The world
does the same check again when it loads the ways, with a limit on the frames it
simulates (`WayFrameBudget`), so a hostile file costs little more than a second and
loses the ways after the limit. A way
also has to save half a second over the graph and the ways before it. The most
used come first, 128 at most.

- `--list` names a file with one recording per line.
- `--with` audits the navigation with the ways of a file, keeps those, and says how
  many recorded moves went each way and how many of them had been slower than 100
  units a second in the half second before.
- `--report` writes all findings, which `navtool export --audit` shows on the map.

Recordings of another map or map version, without a CRC, or damaged are skipped,
and nothing of them counts. The 625 to 851 recordings of each of four maps take 1
to 2 minutes and up to 1 GB of memory:

| Map | Recordings | Ways learned | Places covered by those | Places refused | Moves of the kind `move` left in other recordings |
| --- | --- | --- | --- | --- | --- |
| de_dust2 | 851 | 77 | 110 | 47 | 29% fewer |
| de_train | 625 | 60 | 87 | 59 | 57% fewer |
| de_inferno | 769 | 29 | 27 | 65 | 39% fewer |
| de_nuke | 706 | 39 | 38 | 130 | 40% fewer |

The last column is for the ways of 200 recordings, tried on 60 others.

A ways file ("BBWAYS", version 1) is little-endian: a 64-byte header with the
magic, the version, the map CRC and the numbers of ways and of recordings, then 40
bytes for each way: the takeoff and the landing (three f32 each, feet positions),
the run-up and the slowest top speed (f32), the style (0 walk off, 1 jump, 2 jump
and duck) and how many people used it (u32). It names no recording and no player.
Files for another map CRC, of the wrong size, or with values out of range are
refused. The world takes one as `ways_data`, and tries every way again on the map
it has.

The server ships files only for maps where ten learned bots were seen to land at
least 85% of 50 ways or more, and at most 5 points fewer than of the jumps and gaps
in the same runs:

| Map | Rounds | Ways landed | Jumps and gaps landed | Slower than 100 units a second just before: bots | People on the same ways | Shipped |
| --- | --- | --- | --- | --- | --- | --- |
| de_dust2 | 16 | 95 of 98 | 79 of 82 | 49% | 66% | yes |
| de_nuke | 24 | 71 of 71 | 110 of 127 | 18% | 74% | yes |
| de_inferno | 14 | 8 of 8 | 8 of 10 | 7 of 8 | 80% | no, too few |
| de_train | | | | | | no, not tried with this file |

Bots take them by default; `bot_brain_nav_ways 0` turns them off. Before that became
the default, bots that take ways, break things and take turns on ladders were compared
with bots that do none of it:

| | Without, two sets | With, no ways | With ways |
| --- | --- | --- | --- |
| Detector, de_dust2 | 0.822 and 0.871 | 0.875 | 0.877 |
| Detector, de_nuke | 0.877 and 0.881 | 0.872 | 0.876 |

The detector tells bots from people by what a spectator sees, and lower is more like
people. The numbers are the mean AUC of seven games of 20 minutes, each game scored by
itself with samples 0.043 s apart, so they are not comparable with the AUCs elsewhere in
this document. Each set had to stay within 0.01 of the worse set without, which on
de_dust2 left little room: ways do not make bots look more like people, and the two
sets without differ by more than anything seen here. In these games 870 of 896 ways
landed. In a match on both maps the bots with all three won 92 of 163 rounds, 56%,
against bots with none, so they do not play worse. All of these games were played with
every weapon allowed.

On de_nuke most of them were one way. In a run of de_dust2 with
`bot_brain_nav_ways 0`, 13 rounds, 69 of 73 jumps and gaps landed. On de_train bots
come by a way about once a round, too seldom for a test of this length. The
last column but one is from recordings, not from a demo of these runs.

### Coordinator

Players do not move alone: they call out what they see, take sites together
and split up to cover them. A **coordinator** is what a team knows together
and where it sends each of its players. Its memory, `TeamMemory` in
[`team.h`](../src/botbrain/team.h), keeps for one team where its players
last saw each enemy still alive (in their line of sight and within 60° of
where they looked), where players of both teams died this round and the
site the bomb went down on (the objective nearest a live terrorist then).
Apart from that, for its bots and not its model, it notes where its players
heard enemies fire: within 1250 units of one of them, where gunfire falls
silent in Half-Life, and not with a knife or a silenced weapon
(`BB_PLAYER_FIRING`, a shot within the last quarter second). A bot thinking
with its team's coordinator in its snapshot (`bb_snapshot.team`) hears the
newer of the two for each enemy as a callout: unless it sees that enemy or
saw it itself since, it remembers it at the middle of the navigation area
named, half a second old. Bots that knew only what they saw themselves
ignored their teammates' fights and deaths. A coordinator created without a
model only does this, and sends nobody anywhere. A
round starts when the freeze period ends or the round timer is set back by
more than 30 s, as spectators see it, and ends when a team is out.

The coordinator knows no map. Every 2 s (`TeamDecisionSeconds`) it goes
through its team's live players, the people first, then the bots in a random
order, and scores each [region](#regions) of whatever map is loaded for the
player with one network shared by every region. The network sees 24 features
of the round and the player, the same for every region (its team, the time
since the round started and the time left, whether the bomb is down and for
how long, how many of each team live, enemies known and how long since one
was seen, deaths, its health and armor, its weapon's category), and 19 of
the region: whether the player stands there, the walking distance from the
player, and how far it lies from the player, from the nearer and the farther
objective (bomb site or rescue zone), from the site the bomb is planted at
and from each team's spawn, as shares of the walk between the two spawns so
that maps of every size read alike; whether an objective's centre lies
there; and how many teammates stand there, were already sent there, enemies
were seen there (fading by a factor of e every 10 s) and players of each
team died there (every 20 s), each both in the region and summed over the
map weighted by nearness (a factor of e every 600 units). A softmax over
the map's regions gives the odds of each as the player's destination, its
next stop: the first region it goes on to stay in for 4 s
(`TeamStaySeconds`), its own if it stays, looking at most 40 s ahead. The
region a player would be in a set time ahead lies on its way more often than
at its end, and destinations drawn from it every 2 s shifted again and
again: counter-terrorists turned back and forth at their spawn. A player
keeps its destination until it gets there or the model gives it under 5 per
cent, or under 1 per cent in the 8 s after it was chosen; once there, it
stays at least 4 s; otherwise the coordinator draws a new one, never the
destination the bot left in the last 15 s. Without the first 8 s, the stay
and the ban on going back, bots on de_dust2 changed destination every 6.3 s
of live time, 53 per cent of the time within 6 s of choosing it and one
change in nine straight back to where they had meant to go, which read as
wandering; with them, every 10.5 s, 17 per cent and one in 46. A person is taken to head
for the region the model thinks likeliest; seeing where the players before
it went, each bot is sent where a player would go given its teammates'
plans, so a team splits or stacks as players do. A bot is never sent to stay
in the region it started the round in: players run out of their spawn, and
bots told to stay there stood through the first seconds of the round.

`demo2snap --team` writes coordinator training data from a recording that
shows every player, a spectator's or an HLTV demo's:

```sh
build/demo2snap/demo2snap --team match.bbsnap maps/ match.bbteams
python3 tools/botbrain_team_train.py --output coordinator.bbteam teamsets/*/*.bbteams
```

Every 2 s of a live round, each live player of each team is a sample, one
in four kept at random, labelled with its next stop, or the region it was in
when its life, the round or the 40 s ended. A random part of its teammates is shown as already sent
where they went, as the coordinator shows the players it sent before.
Health and armor are known only for a recorder, so in training they are
always unknown and the model learns nothing from them. Training draws each
batch from one map version, holds out one recording in ten by name and
reports how well each map version is predicted; `--unseen` names map CRCs
to leave out of training altogether and test on, as a map the coordinator
has never seen. A `.bbteams` file ("BBTEAMS", version 2) is a 64-byte header
(the magic, version, header size, `TeamFeatureVersion`, the global and
region feature counts, the region count, the map CRC and the sample count),
then per sample a u16 label region, a u16 round number, a u16 team, two zero
bytes, the global features and then each region's features, as f16. A
coordinator file ("BBTEAM", version 2) is a 64-byte header (the magic,
version, header size, `TeamFeatureVersion`, the global and region feature
counts, the layer count, the stay and decision seconds as f32), the f32 mean
and scale of the global and then the region features, then each layer as
for a [model](#learned-policy), the last giving one region's logit.

1,913 spectator and HLTV demos of de_dust2 give 9.6 million samples from
41,745 rounds. A network with hidden layers of 512 and 256 puts a held-out
player's next stop first 61 per cent of the time and among its three
likeliest 85 per cent (37 regions; the most common regions alone: 21 per
cent among the three likeliest). Asked instead for the region a player was
in 12 s later, the same network managed 47 and 76 per cent.

The coordinator file shipped to servers is trained on de_dust2, de_inferno,
de_nuke, de_train, de_cbble and de_aztec together. It puts a held-out
player's next stop first 59 per cent of the time and among its three
likeliest 82 (de_dust2 alone: 59 and 82, against 61 and 85 for a network
trained on de_dust2 only). Trained without de_dust2, it managed 56 and 78
per cent there, so a map it has never seen loses little; on de_storm,
which none of the demos show, it leads bots with the map's navigation
mesh alone.

In 25 rounds of bots against bots on de_dust2 with and without it,
terrorists the coordinator led reached a bomb site in 68 per cent of rounds
rather than 40 (players 48), first after a median of 50 s rather than 76
(players 44), and spread over the map's regions closer to how players do
(a distance from players' occupancy of 0.24 to 0.31 rather than 0.31 to
0.49 through the first minute). Counter-terrorists it led still stood at
their spawn for most of the first 10 s, where players run out.

### Training samples

`demo2snap --train` samples a snapshot file the way a live bot decides and
writes a `.bbtrain` file. The maps directory must hold the map's `.bsp` and
the same `.nav` the server uses; a mesh generated for a different build of the
map is refused. So is a `.bsp` whose map CRC differs from the one the demo
recorded: maps changed between releases under the same name (CS 1.5 and 1.6
`de_dust2`, for example), and features traced through other geometry would be
wrong. Spectator and single-player demos record no CRC and are not checked.

```sh
build/demo2snap/demo2snap --train match.bbsnap cstrike/maps match.bbtrain
build/demo2snap/demo2snap --train --interp 0.01 match.bbsnap cstrike/maps match.bbtrain
```

Other players are placed where the recorder's client drew them: interpolated
`ex_interp` seconds behind the newest packet, between the two packets around
that time, and at once after a jump. A bot sees players where they are, so
learning against the newest positions would teach it to trail moving targets.
`--interp` gives the recorder's `ex_interp`; the default is 0.1, the stock client's value.
Players who set it lower (often 0.01 with `cl_updaterate 101`) should be
exported with their value, since the demo does not record it.

Decisions are taken on the recorder's command clock: the first snapshot at
least 1/32 s after the previous decision is the next one. A decision's
features come from its snapshot; its label is the change from the decision's
previous command to the next decision's previous command, divided by the time
between them, so it covers exactly the commands made after the snapshot was
read. Buttons are those held in any command of the window, and the movement
keys and walk are those of the window's last command.

An episode is one stretch of a life: it ends when the recorder dies, leaves
the teams, is teleported (moves faster than 2000 units/s plus 64 units, as a
round restart moves survivors), or snapshots are more than 0.25 s apart. The
first decision of an episode gets no label: after a respawn the client still
sends the view it died with until the server's new view arrives. A decision
whose window is longer than 3/32 s, or whose view turns faster than 5000 °/s,
gets no label either, and the next decision has no previous one.

Demos must be recorded with commands sent every frame. This repository's
client defaults to `cl_movcmd_rate_fixed 1` (with `fps_override 1`), which
sends a command every 10 ms on its own clock; above 100 fps a demo then stores
one command in several frames, and the commands cannot be timed against the
snapshots. The converter refuses such demos; record with
`cl_movcmd_rate_fixed 0` or `fps_override 0`. Any client that reads two server
packets in one frame stores that frame's command twice under one frame number;
those repeats are expected and are not counted.

A `.bbtrain` file is little-endian:

| Record | Bytes | Layout |
| --- | --- | --- |
| Header | 256 | `"BBTRAIN\0"`, u32 version (1), u32 header size, u32 feature version, u32 feature count, u32 sample size, u32 rate bin count, u32 rate edge count, f32 decision seconds, f32 maximum rate, u32 button count, char[64] map at offset 48, f32 rate edges at offset 112, then u32 offset and u32 count of the previous-decision features |
| Sample | 842 | f16 features, u8 yaw bin, u8 pitch bin, u8 forward, u8 side, u8 walk, u8 buttons, u16 flags (bit 0: has previous decision), f32 yaw rate, f32 pitch rate, u32 episode, f32 server time |

Known gaps between demos and the server:

- The freeze period is not detected in demos (its round time counts down the
  freeze instead). Round time is whole seconds on both sides; servers with
  `show_bomb_timer` send the bomb's countdown after a plant, which bots never
  see.
- The bomb counts as planted until the next round in demos, also after a
  defuse; a demo started after a plant does not know of it.
- For what a bot sees, doors are always closed and breakables intact, also
  after one broke; smoke, flashes and sounds are
  not observed.
- Walk is a move slower than 140 units. The Steam client clips moves to the
  weapon's speed before scaling them by `cl_movespeedkey` (0.52), so its demos
  walk at 109 to 135 units (115 with an AK-47, 130 with a knife) and run at
  150 to 250. This repository's client scales first (400 × 0.52 = 208) and
  clips after, so its walking reads as running. A key pressed and released in
  the same frame (a quarter strength, 100 units) also reads as walking.
- Buttons count as held for a whole window when they were held at any time in
  it, so releases shorter than 1/32 s are lost.
- Nothing checks that the `.bsp` and `.nav` used for export match the server's
  beyond the size the mesh records.

## Learned policy

[`model.h`](../src/botbrain/model.h) evaluates a multilayer perceptron: the
observer's features, standardized with the training set's mean and spread,
pass through ReLU layers to 87 logits (37 yaw rate bins, 37 pitch rate bins,
three forward and three side classes, then walk and the six buttons).

A learned bot decides every 1/32 s of server time: it observes, evaluates the
model and draws an action, a rate uniformly inside the drawn bin (exactly zero
for the zero bin) and a coin for walk and each button, from the logits
divided by `bb_bot_desc::temperature` (buttons undivided). Where the previous
decision held the yaw or pitch still or a movement key released, and no enemy
is visible, `bb_bot_desc::onset` scales the odds of every other choice for that
channel first. A bot facing a wall within 80 units, with no enemy seen now or
lately, has the odds of starting to turn doubled and those of pressing forward
cut to 0.4: bots faced walls two to three times as long as players, sliding
along them with forward held. A bot moving faster than 100 units/s with a
wall within 150 units ahead has the odds of starting to turn doubled too:
bots looked at such walls about as often as players but stayed on them
longer, and on de_dust2 their spells of a second or more fell from 0.5 to
about 0.3 a minute (players 0.5, their longest a tenth shorter). A bot that did not fire at the previous
decision and sees an enemy more than 1° off its crosshair has the odds of
starting to fire cut to 0.45: bots opened fire two to four times as often as
players at the same aim error beyond a few degrees. On de_dust2 this halved
the median aim error of bots' first shots, from 6.6° to about 3° (players
1.4°). A bot on its way to a goal region it is not in, with no enemy seen now
or lately, has the odds of letting go of forward after holding it cut to
0.45, and starts forward again at the odds the model gives it rather than
at `bot_brain_onset`: there bots let go of every key twice as often as
players, and the model, taking a stop drawn by chance for one a player
meant, held them still. With every channel's onset damped on the way, bots
sent across the map stood still in about half of their first 10 s of a
round, players hardly ever; leaving the turns undamped too cut their
standing on the way from 23 to 16 per cent but made them easier to tell
from players.
On de_dust2 terrorists then reached the upper tunnels about 16 s into the
round rather than 24 to 32 s (players 6 s). A bot with no enemy seen now or
lately, on a map with [threats](#threats), has the odds of turning toward the
nearest threat place holding at least 0.15 of its area's sightings that an
enemy could be at (`ThreatToWatch`), at rates
that would not pass it within 0.25 s, multiplied by 4 against the other turns
on each axis more than 5° off it; holding the view still keeps the odds the
model gave it; a place in the bot's line of sight counts 30° nearer than it
is, so a bot passing an open doorway checks it rather than one around a
corner. Preferring places in sight outright had bots check fewer places as
they came into sight: of places coming into sight within 1000 units, bots had
their crosshair within 15° of 31 per cent rather than 35 (players 41); with
the lead, 34. Players
keep their crosshair near such a place, and when bots were nudged toward it
more often than they
turned at all, they held still far less than players and were easier to tell
apart. On de_dust2 the median angle from bots' crosshairs to that place fell
from about 28° to 19° (players 14.5°), and to enemies they first saw from 35°
to between 24° and 30° (players 9°). A bot facing that place within 15° and
more than 1° above or below the height of the heads first seen there has the
odds of holding its pitch still halved: facing such a place more than 300
units away, players held their crosshair within 1.5° of that height half the
time, bots a quarter, mostly lower. With places in sight preferred as well,
on de_dust2 bots held it there 38 per cent of the time rather than 28, and
first saw enemies within 5° of their crosshair 26 per cent of the time rather
than 22 (players 39). Bots also pre-aimed places no enemy could be at. A place
early in the round that no enemy could yet have run to from its spawn is left
out: the walking distance from the enemy spawn at 260 units/s, less 2 s of
slack, counted from the end of the freeze time. So is a place that a teammate
within 700 units has a sight line to, and, for a bot running faster than 150
units/s, a place more than 110° from the way it runs. A threat place's point is
the mean head position of the enemies first seen in a region, which can lie in
a wall or between floors, so the bot looks at head height above the ground of
the navigation area nearest it. With those left out, the nearest place left
can be far behind the bot, so places more than 90° off the crosshair are left
to the model (45° did worse). The filtering has a cost: the longest tenth of
bots' turns with no enemy known swept 92 to 106 degrees rather than 79 to 88
(players 52), and neither the cap nor a pull toward the way a bot runs brought
it back. A bot that knows of an enemy it does not see (one it saw, or its
team called out, within the last 5 s), and has not fought it within the last
1.5 s, turns toward the corner that enemy would come round
(`AppearancePoint`): its head when the bot has a sight line to it, otherwise
the farthest point the bot sees along the walk between them, at head height,
found again at most every quarter second or when either moves 48 units. The
odds of such turns are multiplied by 6, at rates that would not pass that
point within 0.2 s; facing within 15° of it, the odds of holding the pitch
still are halved while the pitch is more than 1° off. Before this, bots
moving with such an enemy known had its last known position more than 90°
off their crosshair 17 to 21 per cent of the time, and walked backwards
toward it. On de_dust2 that fell to 12 to 15 per cent. Over four games, the
share of enemies first seen more than 90° off the crosshair fell from about
11 per cent to 8.7, with 2,401 sightings. A bot that sees an enemy within 45° of
its crosshair has the odds of turning toward the enemy's head, at rates that
would not pass it within 0.1 s, multiplied by 8 against the other turns on
each axis more than 1° off it, holding still again keeping its odds: bots
swung toward enemies twice as fast as players and took twice as long to
settle on them. On de_dust2 their median peak turning speed on the way fell
from about 160°/s to 75°/s (players 84°/s) and the aim error of their first
shots from 3° to 4.5° to about 2.5° (players 1.4°). A bot that lost sight
of the enemy it fought within the last 1.5 s, and sees none, turns the same
way toward where that enemy's head should be now: where the bot last saw
it, carried on at its velocity for up to half a second and stopped by walls,
at rates that would not pass it within 0.15 s, the odds multiplied by 4;
bots that lost sight of an enemy for a tenth of a second turned as if it had
never been there. Within a second of losing it, with its crosshair within
2.5° of that point and a weapon whose bullets reach it through the walls
between (`BulletReaches`: rifles and the Desert Eagle pierce one wall, the
AWP, Scout and G3SG1 two, each bullet jumping on 0.4 of its penetration
power from where it strikes one, within the weapon's penetration range), the
bot may fire, its odds of starting to fire multiplied by 4. In a game on
de_dust2, bots' hits on enemies through walls between half a second and
1.5 s after they last saw one rose from 2 to 10, out of about 375 hits. A
bot with no enemy seen
now or lately that turned more than 150° one way over the last second has the
odds of turning further that way cut to 0.25: with no enemy about, players
turned more than 270° within a second about once an hour, bots twice a minute,
a fast turn drawn by chance having no point to stop at. On de_dust2 such
turns fell from about 0.5 a minute to between 0.2 and 0.4; cutting the odds to
0.1 did no better. With no enemy known, players held their pitch still 72
per cent of the time and moved it faster than 110°/s 0.5 per cent of it; bots
did 64 and 1.3, flicking their crosshair up and down. Such a bot has the odds
of every pitch rate but holding still multiplied by 0.85, and those of 110°/s
or more by 0.6 on top: on de_dust2 bots then held it still about 70 per cent
of the time and moved it that fast 0.8. Within a turn, players' turning
speed rises and falls smoothly, while a rate drawn anywhere in its bin made
bots' speed go up, down and up again from one decision to the next a third
more often. A rate drawn in the bin of the previous rate is 0.7 of the way to
that rate; one in another bin is drawn anywhere in it, since pulling it toward
the previous rate as well slowed bots' turns onto what they looked for. Players walk to keep their footsteps
quiet, for seconds at a time; the demos' walk labels, read from move speeds,
flicker, and bots that walked whenever the model drew a walk took a few steps,
ran again, and walked where everyone about was running anyway. A bot walks
when the model draws a walk and quiet has mattered for 0.5 s: it sees no
enemy, knows of one or stands where enemies show up twice a minute or more,
and no teammate within 600 units runs faster than 150 units/s. It then walks
for at least 1 s and until the model has drawn no walk for 0.4 s, and runs
for at least 0.5 s between walks; it stops at once when quiet stops
mattering. The model sees the walks it drew as its previous decisions, since
it continues the walks it started, and a bot shown only the walks it carried
out seldom started one. Simulated on recordings of de_dust2 bots, they walked
14 per cent of their moving time (players 16).
Until the next decision
every command turns the view by the rates over the server time since the bot's
last command (the fallback command's `msec` for the first one, which is
rounded down to whole milliseconds), from the view angles in the snapshot, and
holds the keys and buttons. Movement keys are sent as move values and as key
bits, since ladders, trains and pushables read only the bits; the bits follow the
values when a route, ZBot or a step around a teammate changes the movement. Dead bots and bots off the teams run the fallback command and
start afresh when they live again. Each bot draws from its own generator,
seeded by `bb_bot_desc::seed`.

A model file is little-endian:

| Record | Bytes | Layout |
| --- | --- | --- |
| Header | 128 | `"BBMODEL\0"`, u32 version (1), u32 header size, u32 feature version, u32 feature count, u32 rate bin count, u32 button count, f32 decision seconds, u32 layer count (1 to 8), u32 output count, u32 rate edge count, f32 rate edges at offset 48 |
| Normalization | 8 × features | f32 mean, then f32 scale (one over the spread) |
| Layer | 8 + 4 × (in × out + out) | u32 inputs, u32 outputs (at most 4096), f32 weights by output row, f32 biases |

Loading refuses models trained for another feature version, feature count,
rate bins or decision interval, layers that do not chain, non-finite values,
and trailing bytes.

### Training

`tools/botbrain_train.py` trains a model with numpy alone:

```sh
python3 tools/botbrain_train.py --output policy.bbmodel train/
python3 tools/botbrain_train.py --evaluate policy.bbmodel held_out/
build/demo2snap/demo2snap --evaluate policy.bbmodel held_out/*.bbtrain
```

It skips training files with the same contents as one already read, and holds
out a share of the files (`--validation`, 0.1) for validation, chosen by their
contents so reruns agree. With fewer than five files it holds out episodes
instead, and says so: validation then shares recordings with training. Files
are assumed independent, so recordings of one match from several players can
land on both sides. `--validation-inputs` names the validation files
instead, so whole matches can be kept out of training; a validation file with
the same contents as a training file is skipped. The loss is cross-entropy for the rate bins and movement
keys and binary cross-entropy for walk and the buttons, optimized with Adam. A
share of the samples (`--previous-dropout`, 0.3) is trained without the
previous decision, so the policy does not merely repeat itself.

Validation is checked every `--check-every` training samples (two million)
and at the end of every epoch. Each check reports the loss per action part
with the previous decision and without it; decisions 32 times a second mostly
repeat the last one, so the loss without it, compared with the label-frequency
baseline printed at the start, is what shows a model learned from what it
sees. Every improvement is written to the output at once, through a temporary
file. The learning rate halves after every `--decay-patience` checks in a row
without improvement (2), since one check can be worse by chance, and
`--patience` of them in a row (6) end training with the best weights. Ctrl-C
does the same.
A non-finite loss stops training with an error. Features that never change in
training get no weight at all, so values the training set never showed cannot
push a model around. Samples stream from the memory-mapped files in shuffled
blocks, so memory use stays bounded whatever the corpus size; one epoch over a
million samples takes a few seconds with Accelerate's BLAS on an Apple
M-series machine.

The `--evaluate` modes of the trainer and of `demo2snap` report the same mean
losses for the same files; matching numbers show the server evaluates the
model the trainer built. The trainer skips duplicate and empty files there
too, so compare them on distinct files. One decision costs about 10 µs to observe and 55 µs to evaluate with the
default 256 × 256 hidden layers on an Apple M-series core.

The trainer mirrors the feature layout constants it uses from `features.h`
for one feature version and refuses files of any other.

### Learning from play

A policy learned from demos copies what players do, not why: nothing in the
demos says which of their choices won fights. `tools/botbrain_rl.py`
fine-tunes a policy on what came of its own decisions, with proximal policy
optimisation over [rollout files](#rollout-file) that servers record with
`bot_brain_rollout`. Rewards are counted in kills: a kill earns one and dying
costs one, a player's health in damage dealt earns one and in damage taken
costs one, hurting or killing a teammate costs twice what an enemy earns, and
a round won earns one, a round lost costs one, to every learned bot of the
team still alive.

Each iteration fits a value network (by default 256 × 256 hidden units) to
the discounted returns (0.995 a decision, about six seconds), estimates the
advantage of every decision (generalized advantage estimation, λ 0.95), and
updates the policy with Adam to raise the probability of decisions that did
better than expected. Each decision draws its view, its movement, its fire
and its other buttons separately, and each of these four groups has its own
probability ratio, clipped to 0.8 to 1.2 of the policy that played. A part
the host replaced, fire the library held and the second attack button teach
nothing. The probabilities are those the bot drew from: the model's logits
plus the offsets its sampling biases added, divided by the temperature for
the view, keys and walk. A KL penalty holds the policy near a reference,
the model learned from demos, so bots keep playing like the players they
learned from; its weight adapts to keep the KL per decision near
`--target-kl` (0.05). The value network and the KL weight carry over between
iterations in `--state`.

Self-play makes bots stronger quickly. After four iterations on 32 servers,
a fine-tuned team against a team of the policy learned from demos, sides
swapped between servers, won 67 of 91 rounds and 381 of 551 kills on
de_dust2; the demo policy against itself won 47 of 93 rounds. The cvar
`bot_brain_model_t` gives terrorists a model of their own for such matches.

The KL penalty judges each decision on its own, so it cannot see a policy
that drifts by small steps into states players are seldom in. Fine-tuned for
four iterations without more, bots won fights but stood still 43 % of the
time, 36 % away from their goal, where the policy learned from demos stood
36 % and 29 % and players 35 % and 22 %. With `--humans` (demo `.bbtrain`
files, of the maps in `--human-maps`) the fine-tuner also trains a
discriminator, by default 128 × 128 hidden units, to tell the bots' decisions
from players'. It sees only what a spectator sees of a player's own play:
the body's motion, the view's pitch, the turning and movement of the decision
before, the distances to walls and drops, and whether the nearest enemy is
known and in sight. Each decision earns `--style-weight` (0.002) times the
discriminator's logit that it is a player's, clipped to ±`--style-clip` (4)
and less the mean over the iteration's decisions, so that it pays for
playing like a player, not for staying alive. The discriminator keeps
learning in `--state` from each iteration's play. The default weight gives
the style reward about half the spread of the game's rewards over a
decision's discounted future. Five iterations with it brought standing to
31 %, 22 % away from the goal. A classifier trained apart from the
fine-tuner to tell two-second windows of bots' play on de_dust2 from held-out
demos, by what a spectator sees, did so with an AUC (0.5 when it cannot tell
them apart) of 0.697 rather than 0.731 for the demo policy, and of 0.639
rather than 0.686 by movement alone, while the
fine-tuned team still won 73 of 102 rounds and 434 of 629 kills against the
demo policy on de_dust2.

`tools/botbrain_rl_loop.py` runs the iterations by self-play: it starts
`--servers` dedicated servers (16) on a copy of a server directory, at
`--timescale` (2) with `sys_ticrate` raised to keep the game's 10 ms frames,
for `--seconds` (180) of real time with every bot playing the current policy,
then trains the next policy on what they recorded:

```sh
python3 tools/botbrain_rl_loop.py --server <hlds directory> --config eval.cfg \
    --model policy.bbmodel --work rl/run1 --iterations 40 --maps de_dust2 de_inferno \
    -- --humans demos/train
```

Arguments after `--` go to `tools/botbrain_rl.py`; with `--humans` the loop
compares with the demos of its `--maps`.

At `-timescale 4` a server reached about 98 frames a second, 41 ms of game
time each, rather than players' 10 ms; at 2 with `sys_ticrate 200` it kept
10 ms frames. Thirty-two such servers used about 15 % of an 18-core
M-series machine and recorded about 2.4 million decisions in 180 s; an
iteration of training over them took about 75 s.

#### Rollout file

A rollout file (`bb_recorder_create`) is little-endian: a 64-byte header,
`"BBROLL\0\0"`, u32 version (1), u32 header size, u32 feature version, u32
feature count, u32 output count, u32 record size and f32 decision seconds,
then one record per decision, each bot's in the order it decided:

| Field | Bytes | Meaning |
| --- | --- | --- |
| Episode | 4 | u32, one number per life of a bot in the file; a teleport (`bb_bot_forget`) starts another |
| Time | 4 | f32 snapshot time |
| Reward | 4 | f32 total of `bb_bot_reward` while the decision held |
| Temperature | 4 | f32 the bot's temperature |
| Drawn | 6 | u8 yaw bin, pitch bin, forward class, side class, walk, button bits |
| Flags | 1 | bit 0: the episode's last decision, the bot dead, off its team or teleported (a bot destroyed alive cuts its episode short without it); bit 1: the library held the fire drawn |
| Overruled | 1 | `bb_part` bits of `bb_bot_overrule` while the decision held |
| Features | 2 × features | f16 |
| Offsets | 2 × outputs | f16, what the sampling biases added to each logit |

A record is written when the bot's next decision is made or its episode ends,
so rewards reach the decision that held when they came. A server stopped
without shutting down can leave the last record cut short; the trainer drops
it.

## Moving the library out

The library is ready to live in a project of its own: it includes only the
C++17 standard library and its own headers, and the game reaches it only
through `botbrain/botbrain.h`, a C interface. To move it:

- Take `src/botbrain` (the library, `include/botbrain/botbrain.h` and the
  offline-only `demo/` reader) and `cmake/targets/botbrain`
  (`CMakeLists.txt` and `Sources.cmake`). `Sources.cmake` names its files
  under `CSE_SDK_DIR`; set that to the new project's source folder.
- Copy `src/common/legacy_demo_records.h` for `demo/`, which includes it;
  the engine and HLTV keep the original. It includes nothing but the
  standard library, and neither `cs_server` nor the library proper needs
  it.
- Take `tests/native/botbrain` (the fixture, its C-header check and
  `nav_bench`), `tools/demo2snap`, `tools/navtool` and `tools/botbrain_*.py`
  with their tests (`tools/tests/test_botbrain_*.py`). The fixture, which also
  compiles `navtool`'s sources, and both tools find the library through
  `CSE_ROOT` and `Sources.cmake`, and include
  `cmake/PlatformDefaults.cmake` and `cmake/MSVCDefaults.cmake`: copy those
  two as well. Copied this way into an empty folder, the fixture built and
  passed, `demo2snap` built, and the Python tests passed with NumPy.
- Leave the game side here: `src/cstrike/regamedll/bot_brain_adapter.*`,
  `bot_brain_grenades.*`, `bot_brain_nav.*`, their hooks in `cse.patch` (`BotBrain_RegisterCVars`,
  `BotBrain_ServerActivate`, `BotBrain_ServerDeactivate`, `BotBrain_OnEvent`,
  `BotBrain_CommandDue`, `BotBrain_SetsCommandRate`,
  `BotBrain_ExecuteCommand`, `BotBrainGrenades_Throwing`) and the deployed
  models under `src/deploy/zbot/cstrike/botbrain`. In
  `cmake/targets/cs_server/ReGameDLLTarget.cmake`, link the library from
  its new place, as a subdirectory, an installed package or a prebuilt
  archive.

What the game still lends the library, to replace before it stands alone:

- Regions, threats and the coordinator's places come from the map's ZBot
  `.nav` file, which the server generates or ships; the
  [generated navigation](#generated-navigation) reads only the `.bsp`.
- ZBot still runs a bot that fights, buys, throws a grenade, plants,
  defuses or flees a bomb, picks routes for the coordinator's regions, and
  assigns its tasks; the adapter overrules it where the sections above say.
- The adapter reads the round, the bomb and each player from ReGameDLL
  (`DescribeRound`, `DescribePlayer`); another host fills `bb_round_state`
  and `bb_player_state` the same way.

## Building and testing

The library builds as part of `cs_server` with the runtime and game-module
presets. Its sources are listed in `cmake/targets/botbrain/Sources.cmake`. The
build inventory skips static-library target directories; the modules that
link them report them in their link libraries.

The [native fixture](../tests/native/botbrain/README.md) compiles the same
sources and checks the interface without a game:

```sh
cmake -S tests/native/botbrain -B build/botbrain-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/botbrain-release
ctest --test-dir build/botbrain-release --output-on-failure
```

Live bots are best judged over many rounds. A dedicated server started with
`-timescale <x>` runs its clock `x` times as fast as real time (0.1 to 16),
so ten minutes of play take 2.5 at `-timescale 4`; the server needs the CPU
for `x` times its usual frame rate, and players on it see the game sped up.
Without the option the clock runs as usual.
