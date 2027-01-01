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
- A **bot** (`bb_bot`) belongs to a world and has a policy and a
  [skill](#skill).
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
  generated navigation knows what broke. A map knows nothing of smoke: for live
  bots the world adds the clouds the server tells it of (see
  [What a bot sees](#what-a-bot-sees)).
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
  and ladders, joining every floor along a `func_ladder` that sees it, or from
  which a body gets to touch it, but below its top none behind it. Each
  ladder link names its ladder (`NavLink::record` in `NavGraph::Ladders()`):
  the box, and the side of it that has room for a climber; of a box as thick as it
  is wide, the side where a climber has room to touch it.
- **Jumps are tried.** Of the places two areas have for a jump or crouch jump, the
  graph takes one that works. A simulated player tries up to four of them, the lowest
  rise first, from the takeoff, from 16 and 8 units before it and from the side,
  rested and tired from a jump, with the steering of a bot's route
  ([`map/hops.h`](../src/botbrain/map/hops.h)). Of places about as high, those within 48
  units of the line of a learned way come last: whoever jumps up there stands before a
  bot that comes running along the way. `NavLink::hopStart` and
  `NavLink::seconds` keep how the jump begins and what it takes, 3 s more for as many
  of its starts as miss. One that never lands is left out where links that work join
  the two places, and costs 20 s where they do not, so no ground is lost. Jumps higher
  than a player gets under the usual gravity, or through a breakable, are not tried.
  On the 15 stock maps `nav_bench` was run on, the 7,490 pairs of areas with such a jump
  take 0.5 of 12.5 s of building: 6,511 land every time, 413 sometimes, and of the 566
  that never do 103 are left out. A map spends at most 240,000 frames on it, about twice
  what the most did; the jumps left then stay untried.
  In seven games of 20 minutes on each map, against as many with the build before jumps
  were tried and lined up:

  | Landed | de_dust2 before | de_dust2 | de_nuke before | de_nuke |
  | --- | --- | --- | --- | --- |
  | Jumps | 575 of 621 | 444 of 459 | 165 of 170 | 148 of 149 |
  | Crouch jumps | 129 of 222 | 93 of 95 | 142 of 170 | 82 of 85 |
  | Of all these, 55 units and higher | 46 of 126 | 15 of 15 | 6 of 12 | 0 of 2 |

  Routes now take high jumps so seldom that the last row is of few tries.
  Bots are as easy to tell from people as before: the detector described under
  [Learned ways](#learned-ways) gives 0.836 on de_dust2 and 0.856 on de_nuke, against
  0.829 and 0.851, with 0.01 to 0.02 between games of the same build.
- **Gaps are tried** in the same way, with the steering of
  [`map/gaps.h`](../src/botbrain/map/gaps.h): from a stand at the takeoff and 24
  units around it. Of the places two areas have for one, those that ask for the shortest
  leap come first. A gap that never lands is left out where there is another way.
  On the 25 stock maps this leaves 3,619 of 4,050 links, and simulated players that begin
  them from anywhere near land about nine times in ten, against 18 in 100 before, when the
  route jumped from where it was.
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
  built, and left out where that one does not land. One that runs up in the way of
  another costs 0.1 s more than a jump or crouch jump between the same areas, as whoever
  takes it stands before a bot that comes running along the other. Ground that only they reach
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
  weapons and low jumps alike. How tired a player is right now belongs to the
  player, not to the ability: the route is told it.
- **Paths.** `FindPath` is A* over areas by time. A drop off crouch-only
  ground more than 52 units high costs 0.6 s more than the way across and the
  fall: that is about how much longer the hop off the edge takes, so a ladder or a
  detour that is quicker wins. Where the hop would make the landing hurt, from about 165 units
  on, the player creeps over the edge instead, which costs 2 s, in proportion more for slower ones. A jump
  costs what the simulated player took. One soon after another costs the wait for
  legs that get the player up there again too (`NavGraph::RestSeconds`), besides the
  flight and the walk between the two: a crouch jump of 58 units needs over a second
  after the last jump, one of 30 none.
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
  keeping each special move's takeoff and landing. The boundaries are where the
  middles of bodies were tried, 16 units apart, so a tight line may still cut a
  wall's corner. Given the map, `Smooth` moves a ducked body along each line
  (`WalksStraight`) and has the way go round what is hit: up to 40 units aside, or
  through the middles of the boundaries.
  Where something breakable is gone, only the breakables by the line are tried one by one.

[`map/route.h`](../src/botbrain/map/route.h) leads one bot along such a path
(`bb_route_*` in the interface): it plans for the bot's movement, replans when
the destination moves, the bot strays or falls, and every three seconds, and
gives the goal a distance ahead along the way. Before a corner the bot heads for that
until the way behind it is clear. Beside its line, with a wall between it and the next
point, it is led back onto the line, and if a wall hides all of that it gets a new way
after half a second. Along a wall to a doorway it presses into the wall too for the last 40
units, and so slides in: one that turned only once it was there ran past by all it runs
until it reacts, turned back and ran past again, for good. At rest against the edge of an opening
it steps aside by as much as it takes. A step whose face is a little off upright, as some on de_chateau,
holds a player that starts from a stand before it, while one that runs is over it: at rest there the bot
goes back for up to 0.35 s and runs up, once a second at most. A bot that runs for 1.25 s and does not come 32 units
nearer to its goal is led straight from point to point for 2 s, unless the goal itself moved
on, as a teammate does that it follows. Walking stays the policy's;
through a jump, crouch jump, gap, drop, ladder, lift or teleport the route moves the bot
itself, from the takeoff to the landing, jumping at the edge and ducking in
the air where the move needs it, and aims the view on ladders. A drop off
crouch-only ground keeps the bot ducked until it lands. A move that
has not landed after 2.5 s failed, a jump, crouch jump or gap after 5 s, and the route plans
around it for 20 s: planned again at once, a bot blocked at a takeoff on
de_dust2 tried the same jump for 8 s and more. A ladder may take 8 s and a
ducked drop 7 s, longer for a player slower than 250 units a second and at
most 12 s. Friction near a deep ledge takes more speed from a slow ducked player than
its legs give it, so it would creep for two seconds and more; it hops off, also onto a
ladder below, but not where only the hop would make the landing hurt. A ducked drop also fails as soon as the bot stands more than 20 units below its landing.

A jump or crouch jump goes as a person does it. A bot that comes running at a low ledge
jumps as it comes, and brakes in the air to come down on a narrow top. Any other lines
up at the start, a step before the ledge, and stands there until its legs get it up that
high: a jump tires them for 1.3 s (`bb_movement::stamina_ms`), in which the next is
lower. It runs at the ledge and jumps from ground from which the ledge is in reach, not
from the foot of a ramp beside it; if it comes to the ledge too low, it lines up anew.
Where it starts is chosen as it comes to the jump: the route tries the run by the
game's rules from where the bot is, and takes the first start from which it lands, so
the bot does not cross a gap in the ledge on its way there. It begins no jump while it
falls, nor from more than a step below the takeoff, as beside the steps that lead there:
it plans another way for 20 s, which is no failure. If it comes back under that takeoff
meanwhile, the jump is closed for as long, also where there is no other way. The jump has landed when the bot
stands a little in from the edge, or hangs on a ladder there. After two jumps that
missed, or 2 s without getting to the start, it has failed. A jump that did not get it
off the ground is no try, and it lines up again: while a bot throws a grenade the host
takes its jumps away, for a second or more. The view stays the policy's.

Over a gap a bot goes at once if it comes running fast enough along it. Any other steps
back first, 24 to 96 units as there is ground for, runs up and jumps at the edge, or from a
stand where only that lands. It ducks in the air where only that gets it up there, and
brakes to come down where it should.
The route tries by the game's rules which of these lands from where the bot is. If only legs
that are tired from a jump keep it from that, it rests at the takeoff, 1.3 s at most, unless it
is in a fight; if none lands anyway, it takes another way for 20 s without a jump.

A move that landed twice within 15 s leads to where the bot falls off again. For the next 20 s
plans count it as open only after those, with moves up to 48 units beside it: the bot takes
another way that is quicker than waiting would be, and the same one where there is no other.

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
  from the face. The route looks 45 degrees up at the ladder on the way up and 60
  down away from it on the way down, chosen once a climb, and presses those of the
  eight ways of keys that take the bot most nearly its way from there, at about
  273 units a second. It turns the view from where the bot looks, by at most 350
  degrees a second up and down and 540 to the sides, and level again within 30
  units of the landing; a bot that has to turn back presses back
  ([why](#the-view-on-ladders)). On the way it goes sideways to where the landing
  lies, or to where a hatch lets it through, and ducks only below a ceiling, as a ducked
  player climbs at a third of the speed and does not get off the ground at the
  foot; into a crouch-only place it stays ducked until it stands there. At the
  height of its landing it moves along the face, goes over the top,
  lowers itself onto the floor or jumps off, whichever leads there; one that sank onto
  the ladder's top, where no key moves it, jumps up from there. A jump leaves
  the face at 270 units a second, so in the air the bot brakes for a narrow
  ledge. On the way down it slows before the edge and begins to look down as it
  steps off. A bot that
  comes to a ladder round a corner goes by the takeoff. A ladder that leans away from
  its climbers (`LadderShape::lean`; on de_inferno and cs_estate) is touched only some
  units inside its box: a bot at the foot that touches nothing yet goes on into the face,
  and higher up it is before the face though inside the box. At the foot of a ladder a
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
  begins no move, and no move's time runs. So it is while the host has the player
  stand, as beside a hostage or to plant the bomb. A bot that stands on the ground is
  then free of the jump, drop or learned way it was on, without an event: the route
  plans anew from there, to where the bot is sent by then. In the air it goes on with
  the move, and a climb and a ride go on too.
- **Hostages.** With `BB_MOVEMENT_ESCORTS` hostages follow the player. They cannot
  climb, crawl, cross gaps, take learned ways or lifts, or jump onto what is 40 units
  high or more, so each such move counts 20 s longer: the route goes around where it
  can, and takes it where there is no other way. Of the 66 ways from a hostage to a
  rescue zone on nine stock maps the quickest held such a move on 13, and with the
  price none does; the longest detour is 6.5 s, on cs_siege. The route plans anew
  when hostages begin or cease to follow.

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
takeoffs, and from places around those, moved by the game's rules for ladders, and
how fast that turned the view. The lines `plans:` give how long
planning those paths takes, alone, with up to 128 delays on links along them,
and `breaking`. `one walk blocked:` closes each walk of the paths between the
goals, both ways, for 20 s for a player that comes to the area before it: how
many of them it had better wait for, and how much later it arrives around the
others. On de_dust2 that is 18 of 400, and a median of 0.3 s and a tenth over
6.6 s for the rest. `pushes:` is what a route takes to look at a push. With
`--ways <directory>` before the maps' directory, `ways:` says how many of a
`<map>.bbways` file's ways the graph takes, how much longer it takes to build
with them, and how many ways between the goals are quicker, by how much at most,
or longer. The 77 ways of de_dust2 take 0.3 s and make 6 of 12 ways between the
goals quicker, by up to 1.2 s; the 39 of de_nuke take 0.3 to 0.4 s and make 3
quicker, by 0.2 s. The search enters each area at one place, the one reached first,
so a learned way can also cost it a little: 0.2 s on two of de_inferno.

The line `jumps:` says how many pairs of areas had a jump tried, how many of those
landed always, sometimes and never, how many of the last were left out, and what
that took of the build. With `--jumps` the bench also leads a player over every jump
of the graph as a route does, from up to 16 places 16 and 40 units around the
takeoff, standing and running, rested and tired, and says by rise how often it stood on
top within two jumps. On de_dust2, de_nuke and de_train at least 92% do in each range
of rise.

Map files are untrusted input. Loading checks every lump, index and
visibility row, and rejects node graphs with cycles or paths deeper than 1024
nodes; compilers that share identical clip subtrees are supported. Every stock
Counter-Strike and Half-Life map loads, and no live player position in the
local demo corpus lies in solid for its hull.

### Looking at it

With `bot_brain_nav_log 1` the server prints how learned bots fare on their
routes to its console, and with `2` the moves that landed as well; the default
`0` prints nothing. It changes nothing that bots do: what it keeps is read by no
decision. The adapter's
[`bot_brain_nav.cpp`](../src/cstrike/regamedll/bot_brain_nav.cpp) gathers the facts, and
[`bot_brain_watch.cpp`](../src/cstrike/regamedll/bot_brain_watch.cpp), which knows
nothing of the engine, decides what to tell of and writes the text:

```
bot_brain: map de_dust2 crc 451b6da9 ways 77 graph 673d9294
bot_brain: settings de_dust2 log 2 brain 2 type bbot model bc81af88 model-t 0 temperature 1 onset 1 odds-off 15 pace 1 team 1 nav 1 lookout 0 hurry 0 sidestep 0 senses 1 any-weapon 0 break 1 blocks 0 ladders 1 ways 1 ride 0 nade-presence 1 nade-places 0 nade-lead 1 nade-run 0 stops 1 way 0 looks 2 looks-rein 0.3 looks-model 9db74dd8 wall-looks 1
bot_brain: skill de_dust2 3 team ct reaction 0.268 settle 0.331 preaim-cut 0.73
bot_brain: failed de_dust2 (1158 2587 96) -> (1294 2595 129) way time after 2.5 s enemy no tries 1 took-off (1181 2589 96) speed 157 rest 9.9 rose 45/33 touched (1216 2597 96) at (1248 2598 96)
bot_brain: landed de_dust2 (-1368 2568 10) -> (-1368 2584 64) crouchjump after 1.4 s enemy no tries 1 took-off (-1371 2567 10) speed 154 rest 1.5 rose 54/54 touched (-1367 2576 64) at (-1368 2583 64)
bot_brain: blocked de_nuke (632 -1144 -415) -> (648 -1144 -415) strikes 2 for 40 s by func_door
bot_brain: noway de_nuke (632 -1144 -415) to (100 200 -300) sent lead
bot_brain: stuck de_dust2 (285 -346 0) standing 5.0 s to (463 -38 0) stay 16 cause rule-late place way sent lead left 353 next (448 -104 0) move walk on ground by policy share 100 asked 0 keys 0 zbot 100 throw 0 rule walk-on clock 4.8/8.0 reset moving front none
bot_brain: unstuck de_dust2 (285 -346 0) stay 16 after 7.1 s how moved by policy at (289 -312 0)
bot_brain: crushed as_oilrig (-14 320 -649) by func_door
bot_brain: errand cs_siege 6 talk (3507 -443 32) time 71.9
bot_brain: errand de_dust2 4 helps (-420 1210 0) time 64.2 mate 7
bot_brain: moves de_nuke jump 40/42 0.7 s, ladder 11/12 2.1 s
bot_brain: round de_dust2 5 bots 10 lived 379.7 s game 53.6 s frames 3547 longest 0.049 s decisions 12097 throws 3 blinded 0 noway 0.0 s stays 1 movers policy 302.8 s 155, hurry 31.6 s 130, walk-on 4.2 s 4, unstick 11.8 s 8, route 17.4 s 13, fetch 7.4 s 1, task 4.6 s 2
bot_brain: senses de_nuke blinded 5 11.8 s clouds 3 hidden 21.4 s stood 7.0 s shots 143 late 0 held 4 sighted 3
```

Places are feet positions in whole units. After its first part a line goes on with
pairs of a key and a value: one word, whose odd characters become `_`, a place in
brackets, or a number, which `s` may follow. Older logs lack these pairs, and a reader
should pass over keys it does not know.

- `map` comes before a map's first line and has the CRC demos record for the
  map, how many [learned ways](#learned-ways) its navigation has, and a checksum of the
  rest of that `graph`. Ground that only a learned way leads to counts there too.
- `settings` follows it, and comes again at a new round when one has changed: the
  `bot_brain` cvars that change what bots do, without that prefix, and checksums of the
  models' files, `0` for none. `type` is the [type](#zbot-or-bbot) of the bots in the
  game and `brain` how they play, which is always `2` for `bbot`, whatever `bot_brain`
  says. A new such cvar belongs in the table of `BrainSettings` in the adapter.
  `looks`, `looks-rein`, `looks-model` and `wall-looks` are there only with `bot_brain_looks` on. `stops` is `1` where
  bots [stop where people stop](#stops) and `0` with `bot_brain_stops 0` or without the files for it.
  `way` is how much of [keeping to their way](#keeping-to-the-way) bots do, as in `bot_brain_way`.
  `model-version`, `model-t-version` (`0` for no such model) and `decision-rate`, how often
  a second the model decides, are there only when one is a [model that draws
  turns](#models-that-draw-turns), and `seed` only then and with `bot_brain_seed` set. Without it the
  line `start` has the seed. Where the terrorists have a model of their own, theirs is
  `decision-rate-t` and the first the CTs'. `places` is there only when one is told of
  [places](#places): `table`, or `shape` on a map without a table. `course-plan` is there, as `1`, only
  when a coordinator goes by [where its bots went](#where-its-bots-went), as with `bot_brain_way`. Bots
  of a model that draws turns leave out `looks`, `wall-looks`, `stops`, `way`, `odds-off`, `pace`, `onset`,
  `hurry`, `sidestep` and `lookout`.
- `start` comes once a map, after `settings`, where a model [draws turns](#models-that-draw-turns) and
  `bot_brain_seed` is `0`. `seed` is the number that the server took from the clock as it started: given to
  `bot_brain_seed`, it brings back the habits of the bots' first lives. Only the log tells it.
- `skill` is the [skill](#skill) of a learned bot, named by its entity index, as its brain
  is made and when it changes.
- `failed` and `landed` give a move's takeoff and landing as feet positions, its
  name (`bb_route_move_name`), for a failure the cause (`time`: it did not land
  in time, or fell short; `waited`: a teammate stood in the line of fire, or the
  bot's turn on a ladder did not come within 10 s; `turned-back`: it climbed back
  from a teammate on the ladder; `jumped-off`: it could not get back either), and
  whether the bot saw an enemy in the last second. The move `break` is breaking
  something, from the place before it to the one behind it. Then they tell how it went:
  - `tries`: how often the bot left the ground, or got onto the ladder. Onto something
    higher only a jump that the route asked for counts, or one the bot was in already as
    the move began, but not a step off an edge as it lines up, so there are at most two.
    A move that is done without leaving the ground has 0. Breaks, rides, teleports and a
    turn on a ladder that never came have no `tries`, and after `0` only `at` follows.
  - The rest is about the first try, or a later one that came more than 1 unit higher
    when the landing is above. `took-off` is where the bot last stood, `speed` how fast it
    left the ground, `rest` how long it had stood or run there before, 9.9 s at most.
    `rose` is how far it came above the move's takeoff and how far the landing lies
    above that, for a lower landing how far down it came. `touched` is where it next
    stood.
  - `at` is where the bot was as the move ended.
- `blocked` is a walk that a bot found blocked and that all bots now plan
  around: its ends, how many times it was found so, for how long it is closed, and
  the class of what stood there, `world` for the map itself.
- `stuck` is a bot that stayed within 32 units for 5 s although its route led
  at least 100 units further, `pushing` when it pressed movement keys for half
  that time or more, else `standing`; the last place is the goal its route
  gave it. Bots that fight, saw an enemy in the last 5 s, wait for a retake,
  hostages or a ladder, take a lift, plant, defuse or throw a grenade as ZBot does, and all
  in the freeze period, are not stuck. A planned throw, for which a bot stands up to
  4 s, still counts. A bot is reported once until it leaves the place. The keys tell
  why; shares are per cent of the time it stayed:

  | Key | Meaning |
  | --- | --- |
  | `stay` | its number on this map, which `unstuck` repeats |
  | `cause` | what explains it, see below |
  | `place` | `hold` when the bot is in the region of its destination, else `way` |
  | `sent` | who chose the destination: `lead` (the coordinator), `bomb` (to fetch it), `hostage` (an errand) or `zbot` |
  | `left` | how far the way still runs |
  | `next`, `move` | its next point, and the move that leads there |
  | `on` | what it stands on: `ladder`, `ground`, `water` or `air` |
  | `by`, `share` | who moved it for longest, as in `round` |
  | `asked`, `zbot`, `keys` | movement keys that the policy pressed, that ZBot did, and those of the command sent |
  | `throw` | a planned throw |
  | `rule`, `clock` | the rule for a standing bot whose clock runs, its time and its limit: `blocked`, `opening`, `hurry`, `far`, `bomb`, `walk-on` or `none` |
  | `reset` | what last set that clock back: `moving`, `keys` of the policy, `near` (its goal is near and ZBot stands too), `took-over` (a rule moved it), `held` (something else did), `freeze` or `none` |
  | `front` | what a player meets within 16 units on its way: `none`, `world`, `player` or a class |

  The cause is the first of these that holds: `throw`, `pushes` (keys were down) and
  `driven` (something other than the policy had it), each for half the time or more;
  `holds` (`place hold`); `rule-late` (a rule's clock has run since the stay began, but
  takes longer than 5 s); `rule-reset` (its clock was set back during the stay);
  `rule-off` (`reset near`, so no rule had a reason to act); `unknown`, which would be a
  mistake.
- `unstuck` ends each `stuck`: how long the stay lasted in all, `how` it ended, who moved
  the bot then and where it was. It `moved`, or a reason to stand came first: `arrived`,
  `stands` (as for `stuck`, it waits, breaks, plants and so on), `fight`, `noway` (its
  route led nowhere for the moment) or `freeze`; or it `died`, the `round` ended, or it
  is `gone`, as with the map.
- `noway` is a destination that a bot's route found no way to for 1.5 s, once a map for
  each, 64 at most.
- `crushed` is a bot killed by what moves, as a lift or a door: its feet and the
  class of what killed it.
- `errand` is what a counter-terrorist bot, named by its entity index, does about the
  hostages: `fetch`, `rescue` or `none` as its role changes, also for the next hostage,
  `talk` as it stands beside one, `gives-up-talking` after 5 s without success, and
  `waits` and `walks-on` as it waits for those behind. Any bot also writes that it `helps`
  as it sets out to a teammate in a fight or one who fell, by the entity index after `mate`,
  and `stops-helping` as it goes back to its plan or into its own fight. A bot that dies
  writes nothing.
  The time is the server's.
- `moves`, at the start of a round and at the end of a map, counts how the moves of the
  last round ended:
  landed of all, and the mean seconds of those that landed. Those that failed
  with `waited` never began and do not count.
- `round`, after `moves` and at the end of a map, counts from the first command after
  the freeze period: the learned `bots`, how long they `lived` together, the `game`'s
  time, its server `frames`, whether or not a bot sent a command in them, and the
  `longest` of them, without the time in which the log or the brain was off, the policy's `decisions` (32 a second
  while a bot lives, or the `decision-rate` of the settings, fewer when the server is too
  slow), of these two the terrorists' `lived-t` and `decisions-t`, planned `throws`, flashes
  that hit, bot-seconds with a destination and `noway` there, and `stays`. The `movers` are
  who moved the bots, for how long and how often each took over:
  - `policy`, also as it steps around a teammate; `hurry`, the keys set to run through a
    quiet place; `edge`, held back from a pit;
  - `walk-on` along the route and `unstick` by ZBot, the rules for a bot that stands;
  - `route`, which steers over a jump, a ladder and the like;
  - `fetch` (to a dropped bomb), `regroup` (waits for its team or for hostages), `errand`
    (the last stretch to a hostage or into the zone) and `talk` (to a hostage);
  - `task`, ZBot to finish what it is about, and `zbot`, which runs the bot outright;
  - `throw`, `bot_brain_grenade_run` while the bot throws a grenade.
- `senses`, after `round` at the start of a round and at the end of a map, counts what
  smoke and flashes did to learned bots in the last round: the flashes that hit them and
  the time they were blind, and the most clouds at once. They were `hidden` from an
  enemy while the map left a line free to its head, chest or knees but smoke or a flash
  hid it and every other enemy, and `stood` part of that time, slower than 20 units/s.
  Of their `shots`, those are `late` that a bot fired while an enemy was hidden so and
  more than 0.6 s after it last saw one. With `bot_brain_senses 1` hardly any are: only
  those through a wall at one enemy it has just lost there, for up to a second, while
  smoke hides another. The counts go by the game's own rules of sight, whatever that
  cvar says. A teammate in the line of fire `held` a bot back from so many presses of the
  trigger, and `sighted` of them were with an enemy in sight.

A map prints at most 4,000 lines, 20,000 with `2`, then `bot_brain: log full`; none is
longer than 480 characters after `bot_brain: `. No line names a player.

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
  failed a move, found a way blocked or none, and where moves landed. It may be given
  more than once. Lines of
  another map or another version of the map are left out, and places within 48
  units of each other are counted as one: stays by where the bot stood, whatever its goal
  and the cause, the others by both ends. A place tells the causes of its stays, or what
  went wrong with a failed move: it `stayed` (no try), came too `low`, was still `in-air`
  or came down `short`; and how many seconds bots lost there. Lines from another graph
  count, with a warning: give `--ways` if the server had them.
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
stops and buttons, for a jump the rest it needs after another. The stuck places are
listed by how often or by how many seconds, and moves that landed have a layer, off at
first, and a list of their own. `1` and `2`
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

`navtool summary` counts what logs tell, without a map, and compares two sets of games:

```sh
build/navtool/navtool summary new-*.log --against old-*.log
```

```
de_dust2 crc 451b6da9                  7 games     against 7   change
rounds                                     106           108
stays a round                             5.04          5.54   -0.50 +-1.27
  standing                                4.92          5.42   -0.50 +-1.27
  pushing                                 0.12          0.12   +0.00 +-0.11
seconds stood a round                     25.2          27.7   -2.5 +-6.4
jump began / landed                  716 / 95%     558 / 93%   +2% +-3%
...
worst moves by seconds lost:
  85.0 s 34x (1368 2440 34) -> (1352 2424 94) crouchjump time
...
warning: old-3.log: slowed, 13% of its stays were logged late
```

It prints a table for each version of a map: the causes of stays, the moves that began
and landed (one that `waited` never began), who moved the bots, the decisions a second,
the lines of each kind, and the ten moves and places where bots lost most time. `+-` is
two standard errors: from the spread between the games, which takes three in each set, and
for the moves that landed from their number. A difference no larger than that says
little. `--map` takes one map only.

Its warnings name what makes numbers doubtful: games or sets with other settings, another
graph or other learned ways, damaged or full logs, and games whose server was too slow, in
which bots react late and stand more. Those have fewer than 30 decisions a second, or than the
same share, 94 per cent, of the `decision-rate` in their settings, each side by its own model's; or
in older logs over 5% of at least 20 stays told of after more than 5.0 s; with fewer stays
the speed is unknown. `--no-slow` leaves slowed games out.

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
| `CCSBotManager::MonitorBotCVars` | `BotBrain_Frame`, every 0.3 s before the game counts its bots, follows `bot_type`, reads the map again once it was learned, removes bbots that cannot play and, once no bot is left, ends the game's wait for one that learned the map |
| `CCSBotManager::MaintainBotQuota`, `BotAddCommand` | `BotBrain_BotMayJoin` tells whether a bot may join, and why not; `BotBrain_EasiestProfiles` has a bbot join with ZBot's profiles for `bot_difficulty 0` |
| `CCSBotManager::RestartRound` | `BotBrain_RoundRestart` tells whether the bots are of the wrong type now, and `BotBrain_KickBots` removes them. Before that every bot ends what it is saying, so that no speaker icon stays. A bot that learns the map is left to finish |
| `CBasePlayer::Radio`, `CCSBot::StartVoiceFeedback`, `EndVoiceFeedback` | `BotBrain_Silent` ends them at once for a bbot |
| `CCSBot::OnEvent`, `BotChatterInterface::GetVerbosity` | `BotBrain_Silent` keeps a radio command from a bbot and `bot_chatter` from what bbots tell each other |
| `CHalfLifeMultiplay::OnRoundFreezeEnd`, `CBotManager::OnEvent` | `BotBrain_Silent` leaves "Go go go" to a player who is no bbot, after a bbot to one who lives, and keeps the tutor from explaining a radio message of a bbot |
| `CCSBotManager::AnalysisCompleted`, `CCSBot::StartLearnProcess` | `BotBrain_MapLearned` hears that a bot has learned the map, or could not begin |
| `CCSBot::Disconnect` | `BotBrain_LearnerLeft` hears that a bot left while it learned the map |
| `CCSBotManager::ServerDeactivate` | `BotBrain_ServerDeactivate` destroys every brain, the world and the model |
| `CBot::ExecuteCommand` | `BotBrain_ExecuteCommand` may replace ZBot's command |
| `CBot::BotThink` | `BotBrain_SetsCommandRate` and `BotBrain_CommandDue` send learned bots' commands every 10 ms |
| `BuyState::OnUpdate` | `BotBrain_LimitsWeapons`, `BotBrain_WantsPrimary`, `BotBrain_PrimaryToBuy` and `BotBrain_PistolToBuy` choose the guns learned bots buy (see [Weapons](#weapons)). Where ZBot chooses, `BotBrain_EasiestProfiles` keeps `bot_difficulty` from a bbot's choice |
| `CCSBot::OnTouchingWeapon` | `BotBrain_LimitsWeapons` and `BotBrain_TakesDropped` tell whether a learned bot swaps its primary for one on the ground |
| `CCSBot::Update`, `CCSBot::FindMostDangerousThreat`, `CCSBot::Attack`, `AttackState::OnUpdate`, `HideState::OnUpdate` | `BotBrain_Overlooks` keeps ZBot from taking in an enemy that a bbot has not noticed (see [Skill](#skill)) |
| `CBotManager::GetSmokeClouds` | new: tells the adapter where smoke hides players now |
| `CCSBotManager::OnEvent` | `BotBrain_OnEvent` gives bbots their skill as they spawn, credits rewards to recorded bots, begins a round for the navigation when there is no freeze period, and logs learned bots that were crushed |

ZBot still handles joining and buying, except for which guns learned bots buy
(see [Weapons](#weapons)), and team play when there is no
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
bot's brain: a server config runs after the map has started. With `bot_type bbot`
the first bot on a map without a `.nav` makes one, as ZBot does; for ZBot's learned bots run
`bot_nav_analyze` once there. When `bot_brain_model_t`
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
within 60 degrees of where one of them looks, in its line of sight and not
hidden by smoke or a flash, guards it, and once the bomb is planted every terrorist bot guards it. A
bot with a role is not led. The library decides the roles
(`bb_coordinator_bomb_role`) from where the round state says the bomb
lies; the game only carries them out.

On a hostage map one counter-terrorist bot at a time fetches hostages. The game
tells the counter-terrorists' coordinator ten times a second where the living
hostages are, whom each follows and where the rescue zones are
(`bb_coordinator_set_hostages`), as their radar shows it, and it decides the roles
(`bb_coordinator_hostage_role`). The bot with the shortest walk to a free hostage
that does not fight fetches it, and keeps the role while it lives. A bot that
hostages follow goes on to the next free one if that is nearer than the rescue zone
and the round lasts long enough for both walks at 140 units a second and 10 s more,
and else brings them home. A person of the team within 500 units of a free hostage
has 10 s to take it first. A bot whose farthest hostage is over 500 units behind
stands until all are within 200, at most 10 s, and then walks on for at least 3 s
(`bb_coordinator_waits_for_hostages`). With `bot_defer_to_human 1` and a person
alive, bots leave the hostages alone. Before, the plan led ZBot's rescuer elsewhere:
in 51 rounds of cs_siege no hostage was ever touched. Now ten bots touched one in 23 of
111 rounds on cs_italy and rescued one in 13. On cs_siege they still touched none in 44
rounds: fetchers arrive alone and are shot where the terrorists hold, and nobody goes
with them. With terrorists that had no guns they brought hostages home there too.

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
notes where a player of its team fights and where one dies, and for 3 s sends
the two nearest of its bots within 1200 units (and 250 units of height) that
are not fighting themselves there, each to the nearest place it is wanted,
and none already within 200 units (`bb_coordinator_support`). One that is sent stays with
that teammate until his call is over, however near another one calls, and leaves him only for
its own fight, which lasts until a second after its last shot there. Calls end with the
round, also where the next one starts by its timer alone. A player fights when it
fires and itself saw an enemy within the last second, by the test of the
[coordinator](#coordinator)'s memory. That goes for the one who calls and for the one who
might come: a shot at nothing calls nobody, and a bot that fires one on its way goes on to
its teammate. Of a person the test knows only what lay in its view and in a clear line, not
whether it took note.

Before, any shot counted for both. About half of the calls of bots that draw their turns were
then for shots at nothing, and a helper's own ones turned it back to the plan for a moment. The
frames of played games were put through the coordinator with each rule:

| Of a bot's life | Any shot | Only callers judged by sight | Callers and helpers |
| --- | --- | --- | --- |
| 36 games of bots that draw their turns: sent to a teammate | 23 to 26 % | 10 % | 10 to 11 % |
| turned back by a shot of its own at nothing, an hour | 51 to 71 times | 17 to 22 | 0.5 |
| 12 games of version 1 bots: sent to a teammate | 11.9 % | 11.5 % | 11.5 % |
| turned back by a shot of its own at nothing, an hour | 0.1 times | 0.0 | 0 |

These figures are rebuilt, not measured: shots and views come from the play records, on a grid of
0.1 s, and the bots of those games did not act on the changed calls.

Until then a helper was chosen anew ten times a second. It turned back to the plan at each burst of
its own and swapped places with others as they moved. Now it stays, and calls last 3 s instead of
4, so that bots are sent for about the same share of their life. Rebuilt the same way:

| An hour of a bot's life | Chosen anew | Stays |
| --- | --- | --- |
| 12 games of version 1 bots: sent, called off or sent to another teammate | 441 ±81 | 259 ±34 |
| sent out again within a second | 56 ±16 | 8 ±2 |
| sent to a teammate, of its life | 11.5 ±1.8 % | 11.7 ±1.2 % |
| 36 games of bots that draw their turns: sent, called off or sent to another teammate | 364 ±40, 398 ±62 | 193 ±14, 207 ±24 |
| sent out again within a second | 50 ±8, 60 ±13 | 7 ±1, 6 ±1 |
| sent to a teammate, of its life | 10.0 ±0.8, 10.8 ±1.3 % | 10.1 ±0.7, 10.6 ±1.0 % |

The adapter leads a bot sent there before the coordinator's plan, with `bot_brain_lookout 1`
its lookout on the enemy its team called; ZBot keeps its way to the region. Before it,
terrorists won 22 of 28 rounds of learned bots on de_dust2, nearly all by
killing every counter-terrorist; with it (and the lookout, and in 27 of them
hurrying), 22 of 43.

#### ZBot or bbot

`bot_type` says which bot plays:

| Setting | Default | What it does |
| --- | --- | --- |
| `bot_type` | `zbot` | `zbot` or `bbot`, the learned bot with a skill. Any other text counts as `zbot`, and the console says so once |
| `bbot_skill_easy`, `bbot_skill_normal`, `bbot_skill_hard`, `bbot_skill_expert` | see [Skill](#skill) | How good a bbot is at `bot_difficulty` 0, 1, 2 and 3 |
| `bot_difficulty_t` | *(empty)* | The difficulty of terrorist bbots, where `bot_difficulty` then counts for the other team only. For matches of two levels |

How to choose:

- In New Game, the list "Bot type" on the server page. It offers bbot only where the game folder has
  `botbrain/policy.bbmodel`.
- On a dedicated server, `bot_enable 1` in `game_init.cfg` and the other settings, such as `bot_type`,
  `bot_difficulty` and `bot_quota`, in `server.cfg`. The game registers those only after `game_init.cfg`,
  so in that file or on the command line they are lost.
- `listenserver.cfg` runs after the settings of New Game, so a `bot_type` there wins over the list.

`bot_difficulty` is 0, Easy, unless it is set. At 3, Expert, a bbot plays like the learned bot of
`bot_brain 2`.

##### What bbot is made of

The game comes with one bbot, tested as a whole in 12 games at Expert, all but its stops and its looks
past walls, which came later:

| Part | File or setting |
| --- | --- |
| The policy: movement, fire, and the view in fights | `botbrain/policy.bbmodel` |
| [Held looks](#looks): where bots look while no enemy is about, and how they turn there | `botbrain/looks.bbintent`, `bot_brain_looks 2` |
| [Looks past walls](#walls-next-to-a-bot) next to a bot that stands | `bot_brain_wall_looks 1` |
| [Stops](#stops): where bots stand still while no enemy is about, for de_dust2, de_inferno, de_nuke and de_train | `maps/<map>.bbopen`, `botbrain/stops.bbstops`, `bot_brain_stops 1` |
| Where a team goes | `botbrain/coordinator.bbteam`, `bot_brain_team 1` |
| Where enemies [show up](#threats), and [likely are](#presence) at a time of the round, for de_dust2, de_inferno, de_nuke and de_train | `maps/<map>.bbthreat`, `maps/<map>.bbpresence` |
| Grenades only at places where enemies are likely, planned from where the bot will be | `bot_brain_grenade_presence 1`, `bot_brain_grenade_lead 1` |
| How often a still bot starts to act: as the policy learned, in self-play that held it to people's chances | `bot_brain_onset 1` |
| Rules that this policy learned to do without | `bot_brain_odds_off 15`, `bot_brain_sidestep 0` |

Those games against 28 of the first bbot at the same level and on the same maps, with the game module, policy and
settings of [the baseline](#the-baseline). The detector's rows leave out de_train, where it knows no people:

| | This bbot | The first |
| --- | --- | --- |
| Told from people by turning (0.5: not at all) | 0.720 ± 0.010 | 0.771 ± 0.004 |
| Told by movement | 0.687 ± 0.009 | 0.688 ± 0.008 |
| Told by everything | 0.832 ± 0.007 | 0.828 ± 0.007 |
| Seconds stuck a bot-minute | 2.85 ± 0.31 | 3.25 ± 0.18 |
| Bombs planted a round | 0.339 ± 0.048 | 0.413 ± 0.046 |

At Expert it turns more like people and is stuck less. It shoots later and plants fewer bombs, mostly on de_nuke,
and the detector's other two rows have not changed.

**The old behaviour.** These settings, in `server.cfg` or `listenserver.cfg`, are those that learned bots had before.
They belong together with the policy that was shipped then, from an earlier version of the game or
of `src/deploy/zbot/cstrike/botbrain/policy.bbmodel`, under another name. Other changes to the code stay, so bots do
not play as then to the bit:

```
bot_brain_model botbrain/policy-before.bbmodel
bot_brain_onset 0.6
bot_brain_odds_off 0
bot_brain_sidestep 1
bot_brain_hurry 1
bot_brain_lookout 1
bot_brain_looks 0
bot_brain_wall_looks 0
bot_brain_stops 0
bot_brain_way 0
bot_brain_grenade_presence 0
bot_brain_grenade_lead 0
```

A configuration that already names one of these settings keeps its value. The server cannot tell whether a policy
wants the old settings or the new ones and says nothing about it: an older policy plays with the new ones too, but
starts to turn and move far more often than people do. A policy file
of another version is refused, no bbot joins, and the console says so.
Without `looks.bbintent` bots play on and the policy turns their view; the console says that once a map. Without
a map's `.bbpresence` grenades go by the other conditions alone. Without its `.bbopen`, or without
`stops.bbstops`, bots stop as the policy learned. The console names a file that is broken or does not fit the map.

ZBot, `bot_type zbot`, is still the default and is not touched by any of this.

##### Changing the type

All bots in the game are of one type. While there are some, a new `bot_type` counts from
the next round: they all leave, and bots of the other type fill `bot_quota` again. Where no
round starts, as with bots on one team only or `round_infinite`, `sv_restart 1` starts one. In a
game without bots a new type counts at once, so `bot_type bbot; bot_add` adds a bbot. While a
bot learns the map the type stays as it is, until the first round after. Career matches are
always ZBot's.

A bbot needs the model of `bot_brain_model`, the map and its `.nav`, and never plays as ZBot
instead. Where something is missing no bot joins, `bot_quota` stays as it is, and the console
says what is missing, once a map and again each time the type changes to bbot; on a listen
server the host reads it in the chat too, once in the game. Whoever types `bot_add` is told each
time. Another `bot_brain_model` is tried at once, but a file replaced under the same name is
read only when a map starts or the setting names another file. Where
only the `.nav` is missing, one bot joins and learns the map, and the others follow when it is
done. If that yields no file that can be read, as in a folder that cannot be written, the bot
leaves, and no bbot learns that map again before it is loaded anew. A `.nav` that does not fit
the map, as one made for another version of it, is never replaced: the console says to delete
it. Where somebody kicks the bot while it samples the map, the next one starts afresh. Kicked
later, while it works out hiding spots, it leaves the map without a `.nav` until the map is
loaded again: bbots stay out, and ZBots play without objectives.

`bot_stop`, `bot_zombie` and `bot_freeze` hold bbots where they are: they press nothing and
look where they looked. They join with ZBot's profiles for the lowest difficulty at every
`bot_difficulty`, since the learned bot was measured with those. Where none of these is free, a
bbot takes one for the next difficulty that has any. Its [skill](#skill) is that of
`bot_difficulty` all the same, but with such a profile its shots with a sniper rifle come sooner
and some of what ZBot decides for it differs.

Bbots are silent: whatever `bot_chatter` says, no radio message, no voice, no text and no
speaker icon of theirs reaches a player, "Fire in the hole!" included. They still tell each
other what ZBots say aloud, for example that a site is clear. They do not listen to the radio
either: no order given there changes what they do. What the game itself says stays, such as
"The bomb has been planted" and, where a person is on the team, "Go go go" at the start of
a round.

While ZBot plays, the `bot_brain` server cvar selects what sends its commands; for a bbot
it means nothing. Mode `2` has no skill and does not obey `bot_stop`:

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

The game rounds the time of each command down to whole milliseconds
(`CBot::ThrottledMsec`). With a command about every 10.5 ms a learned bot's movement,
gravity, reloads and automatic fire ran 4.0 to 4.4 per cent slow. The adapter now keeps the
part of a millisecond that is lost and adds it to the bot's next commands
(`bot_brain_clock.*`), so that together they last as long as the time that passes, to within
1 ms. That holds for commands of up to 50 ms: the engine runs a longer one as two halves
(`SV_RunCmd`) and drops an odd millisecond. The adapter starts again from 0 after a death,
a teleport or a gap, on a new map, for a frozen bot and for another brain. ZBot's own
commands are as they were. Measurements of learned bots made before this are not
comparable with later ones.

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

- **Fire.** A learned bot fires only with an enemy it sees now or saw in the
  last half second, or through a wall where it lost one, but not when smoke or
  a flash took it from sight (the library holds fire otherwise; see
  [the policy](#learned-policy) and [What a bot sees](#what-a-bot-sees)), and not
  through a teammate (see [below](#a-teammate-in-the-line-of-fire)). Players in the demos fire
  now and then with no enemy in sight, which in a bot looks like shooting at
  walls and hits teammates. Waiting for the enemy ZBot engages instead held
  bots for ZBot's reaction time, and bots whose ZBot engaged another enemy
  stared at theirs without firing. The second attack button is ZBot's, since
  players press it to zoom, fit a silencer or stab, and the policy cannot
  tell those apart; a bot with a sniper rifle fires when ZBot does, zoomed for
  the range and on target, though not while a flash blinds it, and a grenade flies
  when the bot throws it (see Grenades).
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
  enemy in sight that no flash has blinded considers a throw:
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
    teammate threw at in the last 15 s and an enemy can have run to from
    its spawn by then (260 units/s, less 2 s of slack, as for the places a bot
    [looks at](#learned-policy)): a flash bursting at its heads'
    height, as above, or else an explosive at their bodies'. Without that last
    condition, 61 per cent of such plans came in a round's first 10 s, and in 64
    per cent of the throws the nearest enemy was over 1500 units from where
    the grenade burst.

  The throw is the view whose flight, simulated with the game's throw speed,
  gravity, bounces and hops along the floor, bursts nearest the spot: a sweep
  of pitches toward it, then nearby views. Traces pass through sky, in which
  a real grenade stalls, so a flight entering sky is no throw. The flight
  carries the thrower's velocity, as the game's does, and the bot keeps
  moving: players stood a quarter of the time they held a grenade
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

  Five settings change or watch this. Presence and lead are 1 by default, the others 0:
  - `bot_brain_grenade_presence 1` with `maps/<map>.bbpresence`
    ([presence](#presence)): the throws ahead and the smokes also need an enemy likely
    near. In half or more of people's games a living enemy was within 1000 units of the
    place at the time the grenade goes off, 3.35 s after the plan, or the bot's team saw
    an enemy within 1000 units of it in the last 10 s. A refused place is asked for again
    0.5 s later and counts neither as the round's throw nor as thrown at. Throws at an
    enemy in cover stay as they are.
  - `bot_brain_grenade_places 1` with `maps/<map>.bbnadeplaces`
    ([people's places](#peoples-grenade-places)): where the bot would consider the
    round's throw ahead, it first tries up to four places people of its team threw at from
    within 250 units and 10 s of the round, the most used first, with the kind they
    used. It starts from up to four views people threw with, then turns and tilts the
    best of them, four flights at a command, for a burst within 150 units of theirs. The
    throw ahead's conditions hold, but for the rate of first sightings; a smoke need not
    be where an enemy can have run to. Presence, when on, decides here too. If no place
    gives a throw, the throw ahead above follows.
  - `bot_brain_grenade_lead 1`: a throw is planned from where the bot will be when it can
    let go, about 1.3 s later, not from where it stands (below). It belongs together with
    `bot_brain_grenade_presence 1`: alone it lets through many throws that used to be given
    up, and wasted ones rise from 0.22 to 0.39 a minute in the replay below (0.41 before
    bots kept off their own explosives).
  - `bot_brain_grenade_run 1`: a bot on its way runs on while it throws, and one whose pin is
    still in puts the grenade away once it sees an enemy (below). Off by default.
  - `bot_brain_grenade_log 1` writes the [log](#grenade-log).

  With any of the first three on, three faults go too. A throw given up is none: the
  place is free for the team again, and the bot plans its next throw 3 s later.
  A bot that finds no throw near its planned burst any more looks in turn for any that
  would have done for the plan. And a bot that runs across its throw aims beside the
  place by what its own speed adds to the grenade's; before, it mostly found no throw.
  Without the map's file a setting changes only that; a file for another map CRC is
  refused with a line in the console.

  Replaying these rules over 1982 minutes of bots' recorded moves on de_dust2,
  de_inferno, de_nuke and de_train, every bot with all four grenades in each life, gave:

  | Settings | Throws a minute | Wasted | Throws given up |
  | --- | --- | --- | --- |
  | all three 0 | 0.87 ± 0.03 | 0.44 ± 0.04 | 54 % |
  | the faults' repair alone | 1.32 ± 0.06 | 0.42 ± 0.03 | 47 % |
  | presence | 1.05 ± 0.05 | 0.27 ± 0.02 | 49 % |
  | people's places | 1.35 ± 0.08 | 0.43 ± 0.03 | 46 % |
  | presence and places | 1.17 ± 0.04 | 0.29 ± 0.02 | 52 % |

  In that replay a smoke given up could begin again at once. With the wait of 3 s for
  every sort, presence gives 1.02 throws and 0.28 wasted, both together 1.15 and 0.30.
  The bots move as recorded, whatever they throw, and real ones have grenades in
  about half of their lives only, so only the differences count.

  With `bot_brain_grenade_lead 1` the bot is taken to
  go on at four fifths of its speed until the grenade is in hand and its pin out: up steps, down
  slopes and along walls, by hull traces. In 14,074 moments of recorded play in which bots
  moved, on the four maps, 1.3 s later they were on average this far from where each guess put them:

  | Guess | Units off |
  | --- | --- |
  | stands still (as with 0) | 187 to 191 |
  | goes straight on, through walls | 140 to 155 |
  | goes on, and along walls | 113 to 128 |
  | the same at four fifths of its speed | 111 to 121 |

  The way of the mesh to where the bot really was 6 s later, which no server knows, did
  no better by itself (116 to 141), so the route is not asked. A guess stays over 100
  units off, so the plan must also work from half as far (two fifths of its speed) and from as
  far as the bot can run, one place a command; one that does not is dropped before the
  grenade comes out (`narrow` in the log). Until the pin is out the bot checks its aim every
  0.2 s from where it will be then. While no throw works it leaves the pin in, and after
  1.5 s it puts the grenade away. The price of waiting as long with the pin out: 6.5 % of the
  throws begun with presence end with a pin held over 1 s and the grenade put away, against
  3.8 % if it waited 0.5 s then, which would give up 2.7 points more of them.
  A flash must stay out of the thrower's sight, and an explosive 350 units from it, not only
  where it lets go but at three moments of the 1.5 s it would run on, wherever it looks.
  A plan not begun is dropped when an enemy comes into sight, when the setting goes off and
  after 0.5 s, since nobody asks a bot for a throw while its route holds it or it talks to a
  hostage. A dropped plan counts neither as the round's throw nor as thrown at.

  Replaying 2835 minutes (22 games on the same four maps) with and without it, ± one standard error
  of the difference, by game:

  | Settings | Lead | Throws a minute | Given up | Given up, pin out | Wasted | Flashes the thrower saw | Explosives near the thrower |
  | --- | --- | --- | --- | --- | --- | --- | --- |
  | both 0 | 0 | 0.86 | 54.6 % | 41.7 % | 49.7 % | 23.0 % | 16.5 % |
  | both 0 | 1 | 1.31 (+0.45 ± 0.02) | 38.3 % (−16.3 ± 0.8) | 12.8 % (−28.8 ± 0.7) | 49.2 % (−0.4 ± 1.4) | 15.0 % (−8.0 ± 1.6) | 6.8 % (−9.7 ± 1.0) |
  | presence | 0 | 1.06 | 48.7 % | 34.1 % | 34.7 % | 26.7 % | 12.1 % |
  | presence | 1 | 1.05 (−0.00 ± 0.01) | 40.8 % (−8.0 ± 0.7) | 13.1 % (−20.9 ± 0.8) | 35.9 % (+1.2 ± 0.9) | 15.0 % (−11.7 ± 1.8) | 6.2 % (−5.9 ± 1.4) |
  | presence and places | 0 | 1.16 | 52.1 % | 41.5 % | 33.5 % | 21.1 % | 8.5 % |
  | presence and places | 1 | 1.15 (−0.02 ± 0.01) | 38.0 % (−14.1 ± 0.8) | 12.2 % (−29.3 ± 0.8) | 33.2 % (−0.2 ± 1.4) | 13.7 % (−7.4 ± 2.5) | 3.1 % (−5.4 ± 1.2) |

  Both shares given up are of the throws begun; near is within 350 units and in sight. It does
  not make throws less wasted, and it shifts them from flashes to explosives: with presence
  flashes fall from 0.33 to 0.29 a minute and explosives rise from 0.30 to 0.33, with places
  too from 0.23 to 0.20 and from 0.34 to 0.37. Flashes in an enemy's sight do not rise:
  0.095 to 0.088 a minute with presence, 0.083 to 0.069 with places too. When an explosive was
  checked only against where the bot let go, 15.0 % with presence and 10.8 % with places too
  went off near the thrower; keeping off them costs 0.02 and 0.01 throws a minute and 2.0 and
  1.4 points more given up. The places the plan must work from were chosen on de_dust2 and
  de_inferno. In the games below, three a map, throws given up fell by 9 and 16 points there and
  by 4 and 5 on de_nuke and de_train. A command still flies one sweep of
  flights at most for a throw begun or tried; the mean command took about twice as long (2 to
  5 instead of 1 to 3 µs with presence), one in a hundred up to 0.29 instead of 0.01 ms, one
  in a thousand 0.6 ms either way. Most of what is still given up is for an enemy that comes
  into sight.

  In the first real games, 12 without and 12 with it, of 20 minutes each on the same four maps
  and with presence on in all (1600 and 1597 minutes lived), bots began 1234 and 983 throws:

  | | Without | With |
  | --- | --- | --- |
  | Throws a minute | 0.42 | 0.39 (−0.03 ± 0.04) |
  | Given up | 46.6 % | 37.6 % (−9.0 ± 2.6) |
  | Given up, pin out | 33.8 % | 9.4 % (−24.4 ± 2.3) |
  | Given up, pin in | 12.8 % | 28.3 % (+15.5 ± 1.8) |
  | Wasted | 30.6 % | 31.4 % (+0.8 ± 4.6) |
  | Flashes the thrower saw | 18.4 % | 20.2 % (+1.8 ± 4.6) |
  | Flashes a minute | 0.16 | 0.12 (−0.04 ± 0.01) |
  | Explosives a minute | 0.13 | 0.14 (+0.01 ± 0.02) |

  Fewer throws are given up, by about as much as in the replay, and far fewer with the pin out;
  but of the bots' flashes, 250 and 183, the thrower saw no smaller share. The games with it
  also had other looks (`bot_brain_looks 2`), so not every difference is its own, and they were
  played before bots kept off their own explosives and dropped old plans.

  `bot_brain_grenade_run 1` minds a bot's feet and eyes while it throws:
  - *Feet.* The policy's self-play had no grenades, and it lets go of its movement keys while it holds
    one. In 997 throws of 18 games 21 % of the bots stood as the grenade came to hand and 44 % as it
    left, four in five of them without a key; of 5331 throws by professionals 18 % were made standing,
    17 to 18 % of every kind. So from the plan until the throw is over (0.8 s after the grenade left)
    a bot on its way is led at full speed: along its route, or on the way it runs where the route ends
    within 325 units, is missing or leads back and the map leaves that way free, until a wall ends it. One
    that stands stays until its policy sets it out, also in the middle of the throw. (Held on its place
    against its policy's keys, it passed for a stuck bot: in the four games below ZBot walked 42 of 69 such
    bots away for a second.) A rule that frees a stuck bot,
    keeps it off a pit or steers it over a jump still comes first, and a bot that gets nowhere for
    0.3 s is left to its other rules. The forecast above then takes its full speed along that way.
  - *Eyes.* A throw is given up for an enemy by ZBot's word, and ZBot takes no enemy while it holds
    a grenade: of 111 throws in two games an enemy had a clear line to the bot in the last second of
    24, and ZBot knew of none. The bot's own sight knew of 22. With the setting it
    decides until the pin is out, after which a grenade can only be thrown, and no throw is planned while
    it sees an enemy.
  - *ZBot's throws.* ZBot lined up a throw of its own, and moved the bot, with a grenade that was out
    for a planned one, when it recognized an enemy or its safe time ended. Now it leaves that one alone
    (`cse.patch`), until `bot_brain` changes and the bot is ZBot's again.

  Four games of 20 minutes with it and four without, on de_dust2 (twice), de_inferno and de_nuke, ± two
  standard errors over games. They are few: only the first row differs by more than that. They were played
  before a standing bot set out in the middle of a throw.

  | | Without | With |
  | --- | --- | --- |
  | Stands (under 50 units/s) as the grenade leaves | 36.9 ± 13.0 % | 21.0 ± 3.0 % |
  | An enemy has a clear line to the thrower in the last second | 19.4 ± 11.2 % | 9.5 ± 4.0 % |
  | Throws a minute | 0.46 ± 0.06 | 0.44 ± 0.04 |
  | Given up an hour, for an enemy | 5.9 ± 2.2 | 10.4 ± 3.4 |
  | Given up an hour, for all else | 12.2 ± 3.5 | 11.4 ± 4.5 |
  | Went off over 150 units from where it was aimed | 10.2 ± 4.2 % | 11.0 ± 4.3 % |
  | Median distance from the place it was for | 88 units | 101 units |

  Then 36 games with it, a standing bot setting out too, and 36 without, on de_dust2, de_inferno and de_nuke:

  | | Without | With | Professionals |
  | --- | --- | --- | --- |
  | Stands as the grenade leaves | 41.1 ± 2.1 % | 16.6 ± 1.8 % | 17.9 % |
  | An enemy has a clear line to the thrower in the last second | 16.5 ± 2.1 % | 9.8 ± 1.8 % | 4.7 % |
  | Throws a minute | 0.490 ± 0.022 | 0.450 ± 0.028 | 1.2 |
  | Hits by grenades per 100 explosives | 26.5 | 18.1 (−8.3 ± 6.5) | |

  Bots threw less often, although people throw more than twice as much, and their grenades hurt less, probably
  because throws near an enemy are given up. So the setting is `0`.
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
  policy looks. One that [a door carries to and fro](#blocked) gets other keys for a
  moment, whoever moves it. Players in the demos are rarely blocked, so the policy never
  learned to step aside. A bot moving toward a teammate within 80 units
  whose body overlaps its line of movement bends its movement away from
  them, the more the closer they are, at the same speed, as players step
  around a teammate before they reach them. That overrules 93 per cent of the keys
  the policy presses toward a teammate so near, and self-play learns nothing from
  overruled keys: `bot_brain_sidestep 0`, the default, leaves the rule out where the
  policy moves the bot. The shipped policy learned without it, and
  [teaching bots to keep out of each other's way](#learning-from-play) needs that; `1` is for older policies.
  Where the route
  walks the bot, the rule holds either way. With `bot_brain_nav_blocks 1` the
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
  A bot with a [model that draws turns](#models-that-draw-turns) has
  [another test](#blocked) instead of this one and of the rules for stalled bots below.
- **Turning back.** A player lets go of forward for 0.1 to 0.3 s before pressing back.
  When a rule took a bot's keys, gave them back or changed its mind, forward could
  become back at once, so the bot then holds neither key for 0.2 s. The policy's own
  keys are left alone. In six games on de_dust2 and de_inferno such turns made while
  running straight fell from 4.1 to 1.2 a minute for each bot.
- **Stalled bots.** A bot that stands still, pressing nothing, for 2.5 s while
  its goal is more than 400 units away moves as a blocked bot does, for at
  least 1 s. A player
  who stays put has their goal at their feet, since it is where they are six
  seconds later; ZBot's goal stays ahead of a bot that stops, and the policy,
  never shown that, could stand there for good. After 3 s, bots stood a
  median 2.2 s in each such pause early in the round, which read as idle; after
  1 s they stood a quarter less than players, and the sudden starts gave them away.
  Nearer its goal, a bot that
  stands for 8 s while ZBot, not attacking, would walk on along a path ending
  more than 100 units away moves as ZBot moves it for at least 2 s; a
  counter-terrorist looking for or going to defuse the bomb waits 1.5 s.
  Such bots had stood at hiding spots and short paths for 10 to 20 s with no
  enemy about, and some sent to defuse let the clock run. On de_dust2 spells
  of 10 s or more standing with no enemy about fell from 0.14 to 0.01 a
  minute (players 0.16, mostly holding an angle), when the limits were still 1 s
  and 4 s. In the first 8 s after the
  freeze period a bot with its goal far away waits only 0.2 s and is then
  moved on for 1.5 s: players run out of their spawn, while the policy, shown
  players who stood there buying, stood a median 1.8 s first. A stalled bot
  with a route moves along it, toward its next point, rather than as ZBot
  moves it, since its goal lies on the route, until it stands 0.3 s doing
  so: then ZBot, which gets unstuck, moves it. With 1.5 s pauses, 0.5 s
  moves on and moves along the route however blocked, bots on de_dust2 stood
  5.4 to 6.4% of live time pressing nothing with no fight, hold, task or
  wait to explain it, and 82 to 155 bot-seconds in 20 game minutes in spells
  of 2 s or more, one of them 9 s pushing into a wall; with 1 s pauses, 1 s moves on
  and routes that plan around a failed jump, 4.1% and 36. Neither was measured again
  with today's 2.5 s and 8 s, with which bots stand longer.
- **The last stretch.** On the last 600 units of a path to plant the bomb it
  carries, or to defuse, a bot moves as ZBot moves it, still looking where the
  policy looks. ZBot plants only inside the bomb zone and defuses only beside
  the bomb, while the policy picks its own spot in its goal's region and can
  stop short of either. A counter-terrorist on its way to defuse moves as ZBot
  moves it all the way once the bomb's time left is under the time to cover
  its path at 140 units/s (the pace of learned bots on their way to a goal),
  defuse and fight for 3 s. The last 600 units to a hostage it fetches and into the
  rescue zone a bot runs along its own route, as the bomb's fetcher does, or as ZBot
  moves it where the route has no way.
- **Hostages.** ZBot is sent on the errand too, since its path leads where the bot's
  route has no way. Within 50 units of the hostage it fetches, with it in view and no
  enemy seen for a second, the bot stands, turns to its face as it turns to a grate,
  and presses use for 0.1 s once the game would give the press to a free hostage;
  from 100 units on it looks at it already. After 5 s without success it goes on for
  3 s before it tries again. While it stands to talk or to wait its route begins no
  move. The policy's own use key does not reach a hostage in view, which would stop
  following, and no learned bot fires while its shot, with a rifle's spread, or uses a
  knife while that, as wide as it hits, may hit a hostage nearer than the player it would
  hit first. The rounds of rifles, sniper rifles, the M249 and the Desert Eagle go through
  a player, so with those a bot also holds fire for a hostage behind the player, if the
  player is near enough for that (1000 units for the Desert Eagle, 4000 to 8000 for the
  others) and the shot hits no shield. A hostage right behind the player counts up to 16
  units aside of the shot, one before the player or far behind up to 40.
  In a fight or blinded, none of this moves the bot. On hostage maps learned bots also
  keep off edges: where their keys or their speed take them over a drop of more than 210
  units they follow their route, or the way nearest it with ground, and brake. On
  cs_siege bots cut the bend before the bridge and fell 500 units.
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
  around (with the lookout if that is on) and does not hurry. A bot that plants, defuses or runs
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
  at walls. A rule turned it from them, until self-play had taught it better:
  now the rule makes the view twitch, one way and back several times
  within a second. Counting swings over 5° on foot with no enemy near, bots changed
  direction four times or more within a second 9.3 times in ten minutes with the rule and 3.8
  without (public players 3.9, professionals 1.8; de_dust2 and de_inferno), mostly since
  the rule cut into a turn of the policy's or turned back its own. Without it bots
  looked no farther from enemies they first saw: over 90° off in 3.7 per cent of 672
  sights rather than 7.1 of 550. So `bot_brain_lookout` is 0 by default.
  With `bot_brain_lookout 1` a bot that has seen no
  enemy for a second, is not blinded, does not fight, climb or throw, has no knife out and
  looks at a wall within 250 units turns toward the point its route's lookout
  (`bb_route_lookout`) picks, from where it last looked, at eight times the
  angle left each second (20 to 540 degrees a second), so it flicks toward an
  angle and settles on it, and then the policy looks again; its movement
  keeps its direction. It turns to one point before the lookout picks another, unless
  it runs away from it.
  With a new one picked on the way, and with a stalled bot turning to the way its
  route moves it, bots turned all the way round: neither turns a bot now where that,
  with what the view turned the same way within the last second, comes to more than
  200 degrees (`bot_brain_turn.*`), and a place it does not turn to does not count as
  looked at (`bb_route_rest_lookout`). A bot that ZBot moves turns to where its route
  goes on, not to where it moves: ZBot's keys go by the view, so the bot turned after
  them without end.
  The lookout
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
- **Blindness.** ZBot moves a blinded bot at random. A learned bot keeps the
  policy's movement instead, and its route goes on with a jump, a climb or a
  grate it has begun, since it knows the map. While a bot has the C4 in hand,
  defuses or makes one of ZBot's own throws, ZBot still runs it, so a flash makes it
  let go of the bomb and stagger off at random too. What a bot looked at when
  the flash hit it does not count as checked.
- **Hurrying.** Players crossing quiet parts of the map run; they walk, stop
  and check only where enemies are expected. Travelling with no enemy seen
  for 5 s and its way's end over 400 units off, bots ran at full speed 31 per
  cent of the time and stood or crept 24 per cent. A bot that has seen no
  enemy for 3 s, does not fight, has over 600 units of its way left and whose
  threats say enemies are first seen fewer than eight times a minute where it
  stands and at its goal (on de_dust2, all but the busiest fifth of the
  ground bots travel) runs along its route when the policy presses no key,
  and stalls only 1.5 s before it is moved on. Without threats for the map only a bot
  after the hostages hurries, everywhere: left to the policy, it pushed for half a
  minute at the walls of a yard whose way out lay round a corner. Travelling, bots now run at full speed 38 per cent
  of the time and stand 19 per cent; hurrying, 47 and 12, measured when it stalled
  0.6 s at most. A hurrying bot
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

  The rule took a bot's keys about 30 times a minute, half of the times for less
  than a tenth of a second, and gave them back, so bots seemed to change their minds.
  In four games of 8 minutes each on de_dust2 and de_inferno in December 2026, bots
  went from forward to back, or the other way, 11 times a minute with it and 8
  without, professionals 7 and public players 4. Without it they moved at 145 units
  a second away from enemies rather than 160, players at 127 to 157. A form that took
  the keys only after half a second off the way and then kept them for a second did not
  help: 10. So `bot_brain_hurry` is 0 by default; `1` brings the rule back. Bots after
  the hostages on a map without threats hurry either way.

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

`bot_brain_onset` (default `1`) scales how often a learned bot starts to
turn its view or to press a movement key after a decision that held it still,
while no enemy is in sight; `1` starts as the model learned, which the shipped
policy needs: its chances to start were [fitted to people's](#chances-to-start-and-stop)
in self-play. Policies from before that need `0.6`. With them live bots drift
into situations their players rarely met and start to act there far more
often than players, though their turns and key presses then last as long as
players'. The model is calibrated (on players' situations it predicts their
rates), so a lower temperature does not help. On de_dust2, bots at `1` turned
in 61% of decisions against players' 42% and changed movement keys half as
often again; at `0.6` they turned in 45% and changed keys 0.13 times a
decision against players' 0.10, and a classifier told them from players
least well. At `0.4` they stood still too long. Changing it restarts every
bot's brain.

`bot_brain_odds_off` (default `15`, the first four) leaves out rules on a learned bot's odds, to see
what one does or for a policy that learned to do without it, as the shipped one did. Older policies need `0`.
It is the sum of:

| Value | Rule left out |
|---|---|
| 1 | turning away from walls sooner and pressing forward at them less |
| 2 | opening fire less while the crosshair is off the enemy |
| 4 | letting go of forward less on the way to a goal |
| 8 | moving the pitch less with no enemy about |
| 16 | looking where enemies show up |
| 32 | turning onto an enemy in sight |
| 64 | turning to where an enemy just lost from sight should be |
| 128 | looking at the corner a known enemy would come round |
| 256 | firing through a wall at an enemy just lost |
| 512 | not turning round and round |

Changing it restarts every bot's brain. The server's log notes it in its settings.

`bot_brain_looks` (default `2`) chooses held looks. The policy draws every turn anew, 32
times a second; a look is a direction that lasts. Networks that learned from people and from bots'
games (`tools/botbrain_intent.py`, a `.bbintent` file) say when a bot leaves its look, where it
looks next and how long the turn takes. The first games, and what was changed after them, are
under [Looks](#looks); games with the changed looks are told of there too.

| Value | What learned bots do |
|---|---|
| 0 | no looks: the policy turns the view |
| 1 | the policy turns the view, and turns that leave the look lose odds |
| 2 | the look turns the view, and the policy keeps movement and buttons |

- A bot has a look unless it saw an enemy or was hurt in the last 1.5 s. It gives its look up
  when it spawns, is teleported or held still, or when something else turns its view,
  and then begins one where its view is.
- While a bot has a look, rules 16, 128 and 512 of `bot_brain_odds_off` do not apply to it.
- Half of the bots look as professionals do and half as players on public servers. Each bot
  keeps its way.
- With `1`, a turn loses odds if, at its slowest rate for one decision, it goes away
  from the look's end or more than 3 degrees past it. Within 4 degrees of it, only a turn that
  ends farther off than that does. `bot_brain_looks_rein` (default `0.3`, 0.01 to 1) is the
  factor. A [record](#learning-from-play) holds it like that of any other rule.
- With `2`, a [hand](#the-hand) learned from people turns the view to the look and holds it there, if the
  file has one. Without one the view goes on a smooth curve through the policy's glide and then rests to the
  hundredth of a degree. A record marks the view as not the policy's own, so training skips the turns drawn.
- Judge `2` only on a server that holds 100 frames a second. Decisions fall between the frames of a
  slower one, and below about 60 fast turns run up to 4 degrees past their end and come back.
  Without a hand, in a model of 95 degree turns in 0.3 s, that was 0 degrees at 100 frames a second, 0.9 at 60,
  3.3 at 43 and 3.8 at 35. Of people's turns that far, a tenth take 0.24 s or less: those ran 6.4 past at 35.
- A look at a place, such as one where enemies show up, goes along with it as the bot walks, but by less
  than 1.5 degrees a decision. If the place moves farther, the look stays where it was. Threat places are
  stored per area and jump as a bot steps into the next, and a view that jumped along flicked. The
  tool's limit is 8 degrees; replayed on people's ways, looks then made 1.8 sudden flicks a minute, and with
  1.5 degrees 0.6 (professional style) to 0.9 (public). People make 1.0. A place that a bot runs past
  within about 300 units also moves too fast to be followed.
- In the tool a look where the bot moves follows it as it changes direction. On a server it stays
  where it was, since a bot that runs where it looks would turn round and round.
- `bot_brain_looks_model` (default `botbrain/looks.bbintent`) is the file, relative to the game
  directory. One file fits every map and both modes: `looks.bbintent` is the model for `1` and for
  `2`. It also holds how looks are drawn, so that there is nothing to set beside it; files of
  versions 1 to 3 give the looks and turns they always gave. For the maps that it knows it says
  [where enemies come into sight](#where-enemies-come-into-sight); on others looks go by the features alone. The
  game comes with one. If it is missing or broken, the server says so once a map and bots play as with `0`.
  With ZBots only the file is not read.

Changing them restarts every bot's brain. While bots have looks, the server's log
names `looks`, `looks-rein`, the file's checksum `looks-model` and `wall-looks` in its settings. On an Apple
processor a look takes about 20 microseconds of a decision and the hand 3, against 13 for the policy's network.

`bot_brain_wall_looks` (default `1`) lets learned bots that stand look [past the walls next to
them](#walls-next-to-a-bot); `0` leaves their held looks as they were learned. Changing it restarts every bot's brain.

`bot_brain_stops` (default `1`) lets learned bots [stop where people stop](#stops); `0` leaves it to the
policy, which stops everywhere alike. Changing it restarts every bot's brain.

`bot_brain_way` (default `0`) lets learned bots [keep to their way](#keeping-to-the-way): `1` has the
[coordinator](#where-its-bots-went) of their team weigh where they went, `2` has them press the keys along their
way more often as well. It counts at once; a change to or from `2` restarts every bot's brain. Bots of a model that
[draws turns](#models-that-draw-turns) are not touched by it.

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
0.15 of a kill looking at the enemy's eyes, nothing 15 degrees off and
-0.15 at 30 or more (`RewardCrosshair`). Players hold their crosshair
where enemies appear; a view that [looks](#looks) turned earns nothing.
Turning bots toward the lookout's angles by rule made
their placement worse, so self-play learns it instead.
When it was still nothing at 45 degrees and -0.15 at 90, resumed from the
deployed policy for 22 iterations on four maps, bots
placed the crosshair over 90 degrees off at 10.7 per cent of first sights
rather than 13.4, with a median of 10.2 degrees rather than 12.4 (pooled
over iterations 13 to 22, about 3,800 sights). Iteration 22 won 60 per cent
of rounds against the policy it started from, and the detector told it
from players no better than before.

`bot_brain_place_costs` (default `0`) also charges a recorded bot for where it is, as a sum
of `1` for being in a teammate's way and `2` for turning back.

- `1`: up to `bot_brain_beside_cost` (default `0.15`) of a kill a second for being near a
  living teammate (`ShareOfCost` in
  [`bot_brain_beside.cpp`](../src/cstrike/regamedll/bot_brain_beside.cpp)), from the first
  moment. When either of the two is at an opening, a door or another way under 100 units wide
  that goes on to both sides, it is all of that within 60 units, falling evenly to nothing at
  130. On open ground it is half within 60 units and nothing beyond. With several teammates
  near, only the dearest counts. Free are the first 6 s of a round, two that both run over 100
  units/s, and the time until 0.5 s after an enemy was in sight. Both of a pair pay, also
  while a rule frees a bot from what the policy walked it into. A bot that a route, an order to
  wait or a run to the bomb or a hostage moves does not, not even while it is freed on such a
  run.
- `2`: 0.2 of a kill for being within 50 units of where it was 4 s before after going more
  than 150 away, while the policy moves it and no enemy was seen for 5 s. The policy does not
  see where it was, and that cost comes about 2 s after it turned back, so it needs a higher
  `--lam`.

What cost `1` answers to, from 6 s into a round on, in per cent of the time alive on de_dust2,
de_inferno, de_nuke and de_train. The bots are 40 files of self-play, the professionals 200
recordings and the public players 50, each with its standard error over files:

| | Bots | Professionals | Public |
|---|---|---|---|
| within 150 units of a teammate | 20.7 +- 0.7 | 15.8 +- 0.6 | 15.5 +- 1.2 |
| within 60, not both running | 3.85 +- 0.21 | 1.27 +- 0.09 | 1.61 +- 0.27 |
| within 60, both running | 1.30 +- 0.09 | 1.11 +- 0.07 | 0.97 +- 0.14 |
| at an opening, both slow, within 60 | 0.60 +- 0.07 | 0.09 +- 0.01 | 0.06 +- 0.02 |
| at an opening, both slow, 60 to 130 apart | 0.90 +- 0.10 | 0.29 +- 0.05 | 0.17 +- 0.05 |

So bots are more bunched than people, and on top of that lack people's last step of distance.
The cost answers only the second. An earlier count had public players within 150 units for 7
per cent of the time, but 55 of its 105 recordings show no teammates at all, and the row above
leaves those out. Beside a teammate at an opening for a second or more, after the first 15 s,
bots spent 0.6 per cent of the time and professionals 0.07 to 0.11, depending on the sample.
Why bots hold each other up is not known. In 35 +- 3 per cent of that time a bot had arrived
where it was sent, but so had 36 +- 1 per cent of the slow bots at openings with nobody near:
that is how often bots have arrived, and no cause.

What the cost would charge if everybody paid it in those games, at `0.15`, in kills per minute
alive:

| | Bots | Professionals | Public |
|---|---|---|---|
| this cost | 0.216 +- 0.011 | 0.073 +- 0.005 | 0.084 +- 0.013 |
| of it at openings | 0.075 +- 0.009 | 0.019 +- 0.002 | 0.016 +- 0.003 |
| of it on open ground | 0.141 +- 0.009 | 0.054 +- 0.004 | 0.069 +- 0.012 |
| all of it within 60 units everywhere, none beyond | 0.322 +- 0.017 | 0.115 +- 0.008 | 0.143 +- 0.025 |

People would pay a third of what bots pay, so the cost also presses a little on what is human.
At openings they would pay a fifth to a quarter, on open ground two fifths to a half, which is
why open ground costs half. Falling to nothing at 130 units on open ground too, at the full price, would
have added 0.30 for bots, but also 0.19 for professionals and 0.21 for public players, who stand in loose groups as
well. At openings the fall is what makes one step back still cost: a cost that ends at 60 units
charges 38 per cent of the time in which bots of the self-play files are slow together within 130 units at an
opening, this one 59; in 28 whole games it was about 52 against 76, enemies in sight not taken off. Of the 41 it misses, 33 are there because it looks only at the two players' own
places, while that count takes in 64 units around each narrow one, and 8 had an enemy in sight. Those places are found by moving a
body 16 ways from each of the two; ZBot's navigation areas do not tell them, as the best rule
made of their sizes and connections covered 65 per cent of the time players spend near openings, and half of the
time it marked was elsewhere. The 16 ways mark only about a third of that time, but are almost never wrong.

An earlier form of cost `1` charged after a second beside a teammate, not in the first 15 s
nor for 5 s after an enemy was seen, and started afresh whenever a rule moved the bot. In those
games it met 14 per cent of the time beside a teammate for a second or more. Charging from the
first moment, from 6 s on, met 87. That figure says little about doors: the same 60 units, 6 s
and 100 units/s define both the cost and the time it is measured against, and it is an upper
one, since in a fifth of that time a rule other than stepping aside had moved the bot, and the
files do not say which. [`tools/botbrain_doors.py`](#how-bots-get-through-doors) counts what
the cost does not define. Bots turned back 0.87 times a minute and professionals 0.71, so most
of what cost `2` would charge is what people do too, and one charge in eight met a bot that
turned back near a teammate.

The shipped policy comes from self-play with cost `1`, at `0.3` a second, and without the rule; what the
cost alone did was not measured. `0.15` is a judgement, not a measurement. A run that changes the cost and
`bot_brain_sidestep` together cannot tell which of them did it, and self-play alone moves these counts: compare with a run of
as many iterations without them.

With no enemy about, players flick to a new angle and stop, where bots
panned: the largest tenth of their turns swept 52 degrees, bots' 98 to 106.
Rules that cut such turns short made bots look for enemies worse, so a
recorded bot with no enemy known also pays 0.0015 of a kill for every
degree a turn sweeps one way past 60 (`LookCost`), a turn lasting
until a decision holds the view still or turns it back. While
[looks](#looks) steer the view nothing is charged. Resumed from the
deployed policy for 20 iterations on four maps, the largest tenth of bots'
quiet turns swept 52 to 55 degrees, the fastest turns fell from 3.5 to 1.3
per cent of quiet decisions (players 1.6), first sights over 90 degrees off
from 8.7 to 7.4 per cent (2,523 sights on de_dust2), and the policy won 54
per cent of rounds against the one it started from. The detector told it
from players as well as before (AUC 0.77 to 0.82): its view now pitches a
little more than before, 68 per cent of quiet decisions still rather than
70 (players 72).

Knowing of an enemy it does not see, a recorded bot pays half as much a degree
for a turn past 90 degrees, and half a kill for each second it looks more than 20 degrees
above or below everything between level and that enemy, unless it climbs or
holds a grenade. That is where bots looked at the sky and turned all the way
round: 3.1 per cent of that time so far up or down (players 1.0 to 1.3), and 69
of the 96 turns of 270 degrees within a second that the policy made in 558
bot-minutes.
Two runs of 20 iterations resumed from the policy deployed then, one with these costs
and the stricter crosshair reward, one with neither. Over eight games each on
de_dust2, about 1,000 bot-minutes, bots turned 270 degrees within a second 0.074
times a minute with them, 0.227 without and 0.200 before training (players 0.04
to 0.08), and looked that far up or down 1.96, 3.39 and 2.69 per cent of that time.
The policy won 53 per cent of 112 rounds against the one it started from. The stricter
crosshair reward did not do its work: first sights of an unknown enemy within 5
degrees stayed at 21 to 22 per cent in all three (players 33 to 42), and those of a
known one fell from 46 to 40 per cent in both runs. The policy trained with these
costs was deployed then; another is deployed now.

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

`bot_brain_play` (empty by default) records what the learned bots do as a
spectator would see it, to tell them from people: each map writes
`<value><map>-<n>.bbplay`. The value is a path prefix, relative to the folder
the server runs in, and `n` counts the files since the server started, which
replace those of an earlier run with the same names. Every 0.043 s of a living
bot's play gives a row, from its first steps after a spawn on: where it
was and looked, how it moved, the keys it held, the nearest enemy and
wall, and the weapon in its hand. View and keys are those the game ran, after every rule, not those the
policy chose. A person's rows stop while a match is paused, when the server's
clock stands still. [`play_record.h`](../src/botbrain/play_record.h) has the
columns. Changing the value starts another file and emptying it ends the
recording; neither touches how bots play. A server stopped without shutting
down can leave the last row cut short. A bot that copies a player with `bot_mimic`
is not recorded meanwhile.

The weapon is the last column, new in version 2 of the file: the game's `WEAPON_*` number of
what the player held as the row began. A press of the attack key with 29 is a stab, with 4, 9 or 25 it
pulls the pin of an explosive, a smoke or a flash, with 6 it plants, and the rest are guns; 0 is
nothing, or a person's recording that does not tell. Every tool still reads version 1. `read_play(path)` in
[`botbrain_detect.py`](../tools/botbrain_detect.py) gives the same 27 columns for both versions, so
what is counted of old and new games is alike and no score knows the weapon; `read_play(path, weapons=True)`
adds the column `weapon`, -1 throughout for a file of version 1. A reader of its own must take the
number of columns from the header (offset 16).

A file of 128 bytes is only the header, without rows: no learned bot walked while
it was open, because none played, all copied a player, or the map or the value
changed too soon. `botbrain_detect.py` leaves it out as too short to score, and
[`botbrain_measure.py report`](#measuring-bots) leaves out its game; both name it.

### Telling bots from people

`demo2snap --play` writes the same record of a person, from a
[snapshot file](#training-data-from-demos) and the maps directory `--train`
takes. The library's own code makes the rows of both, so that nothing but how
they play sets them apart: a person's commands are timed by the client's clock,
and others stand where the client drew them, `--interp` seconds behind.

```sh
build/demo2snap/demo2snap --play match.bbsnap maps/ match.bbplay
python3 tools/botbrain_detect.py --people people.json --json scores.json games/*.bbplay
```

`tools/botbrain_detect.py` measures how well bots are told from people. For
each game it trains a small network on windows of 64 rows, about 2.75 s, of
the game's bots and of people on the same map, and scores it on windows it has
not seen. A score is the area under the ROC curve: 0.5 when bots cannot be told
from people, 1 when they always can. There are three, by what the network is
told:

- movement: velocities, being on the ground or crouched, movement keys and
  walking;
- turning: the turn rates, in the policy's bins, their sizes, and the pitch;
- everything: both, the buttons, the nearest enemy and the nearest wall.

It is never told where or when. People are split into halves by recording,
every other one of each kind training the network and the rest being scored,
with as many windows of professional as of public players in both. The network
trains on windows and on their mirror images, left for right. Of a game
the first 70 % of each unbroken run of rows train and the rest score; its first 10 s
are left out, as the restart when the game commences can leave a bot's freeze
period in them. A run must therefore last about 9 s for its rest to hold a
window: how bots play in shorter lives is not scored. Every game's network
begins with another seed, the game's place in the list. The tool prints the mean
of the games by map and overall, where every map counts alike, with two standard
errors from the spread between games. A game that is damaged, too short or on a
map without people is named and left out; the others are scored.
A game takes about 10 s and the tool needs numpy.

`people.json` names the people: `{"version": 1, "digest": sha256, "maps":
{map: {"pro": [...], "public": [...]}}}`, each entry holding the recording's
`sha1`, its `bbplay`, a path relative to the list's folder, and its `source`.
Each kind needs at least two recordings on a map, and no recording may appear
twice. This makes the list:

```sh
python3 tools/botbrain_detect.py people --pro people/pro --public people/public \
    --used library/split/train library/split/valid --out people/people.json
```

The folders of `--pro` and `--public` hold a `<sha1>.bbplay` for each recording,
named by the SHA-1 of the demo, and a `sources.tsv`, whose lines give the SHA-1,
a tab and where the recording comes from; a line without a tab or without its
play record is an error. Those of `--used` hold files named by the SHA-1 of
recordings a policy was trained on: pass the training and the validation half of
every library that trained one. Such recordings are named and left out. A map
that then has fewer than two recordings of a kind is named too, and no list is
written. Each kind is listed longest first, so that both halves hold about as
much. The digest covers the recordings, their order and what their files hold;
scores from lists of different digests cannot be compared. A map may have a third
kind, `watched`, for [spectators' recordings](#players-of-a-public-server), which these
scores do not use.

Choose the recordings with care, one for each person on a map, or the network is
scored on people it has seen. Make every play record from the demo itself, not
from an old snapshot file (see the [known gaps](#training-data-from-demos)).
Public servers often change how people move: some let them run 3 to 10 per cent
faster, soften landings or hand out parachutes. Check for that against
professionals: how often a player runs steadily at a speed no weapon allows, how
fast he takes off, how high he jumps right after landing, and how often he falls
at a constant speed. With 20 such players of de_dust2, 5 to 7 per cent faster,
in place of 20 at the game's own speed, the same bots scored 0.72 for movement
instead of 0.67.

The list of December 2026 holds such checked players on de_dust2 only. On
de_inferno 7 of its 10 public players and on de_nuke 1 of 4 run 3 to 10 per cent
faster than the game allows. There 6 of 10 and 2 of 4 were also suspected of
cheating: they sent their recording because an admin asked for it or someone
complained, and nobody has cleared them. No better recordings were found.

People do not score 0.5 against people. The network trains on other rounds of
the same game, so it probably learns to know its players, the more easily the
fewer they are. People left out of the list and scored as if they were a game's
bots got:

| People as one game | Movement | Turning | Everything |
|---|---|---|---|
| de_dust2, five professionals | 0.55 | 0.56 | 0.54 |
| de_dust2, five public players | 0.63 | 0.58 | 0.66 |
| de_inferno, three professionals | 0.51 | 0.59 | 0.56 |
| de_inferno, three public players | 0.63 | 0.64 | 0.71 |
| de_nuke, one professional | 0.54 | 0.60 | 0.61 |
| de_nuke, one public player | 0.68 | 0.65 | 0.70 |

These are means of four or five draws, which on de_nuke lie up to 0.23 apart.
Six people of de_dust2 with long recordings, each scored alone, got 0.58 to 0.78
for movement and 0.61 to 0.86 for everything. Bots that all play by one policy
are probably like one person in this, so a score in that range does not show by
itself that they move unlike people. Compare scores with each other, on one
list.

#### What gives them away

The detector tells how well bots can be told from people, not by what, and
hardly notices some habits that a spectator sees at once.
`tools/botbrain_tells.py` counts those in the same play records: a view that
swings back and forth several times within a second, movement keys let go and
pressed again at once, standing by when an enemy was last seen, walking
backwards, how far off the crosshair enemies come into sight, how soon the first
shot follows and how far off it is, crouching with no enemy about, a view held
still, and firing at long range:

```sh
python3 tools/botbrain_tells.py --people people.json ~/BotBrainData/measure/new ~/BotBrainData/measure/old
```

Each folder of games is a column beside the professional and the public players
of the same maps, with the range that eight in ten people lie in. A few people
turn their view restlessly all the time, so their mean of `view bursts` is far
above most of them: look at the range as well.

`forward to back` counts going from pressing forward to pressing back, or the other
way round, within 0.3 s: a bot that changes its mind, or whose keys two rules pull
at. `speed, no enemy` stands beside it because a bot that hesitates less by standing
more is no better.

Some counts need care:

- `first sight to first shot` takes the first press of the attack key within 2 s of a
  first sight, if an enemy is in sight then. Who had the key down just before is left
  out, since that shot answers nothing, and counted in `firing at first sight`. In sight
  means a clear line, even outside the view, as for `first sight`; counting only enemies
  in view made medians up to 0.01 s shorter. A row lasts 0.043 s, so true times are about
  one row longer, for bots and people alike. The weapon is not looked at, which older
  records do not name: pulling a grenade's pin and a stab count as shots.
- `aim off at first shot` is how many units the crosshair passes the enemy's head by, at
  his distance, halfway between the row of the shot and the next. The head is the point
  17 units above the middle of a standing player, 12 of a crouched one: his eyes. In
  degrees bots looked no worse than many people, 1.4 against 1.1, only because they open
  fire from farther away: on de_dust2 and de_inferno their median first shot was at about
  1200 units, that of people at 800. In units they are off by 28, people by 15, and at
  equal distance they are further off too: 21 to 23 against 13 to 15 between 400 and
  800 units, 32 to 33 against 16 to 17 over 1200.
- At most a third of the gap is aiming at the body. Bots pass the head by 17 units to the
  side, people by 10, and aim only 5 below it, people 3. Measured to the nearest point between head
  and feet, bots are still 21 off and people 11.
- The enemy at the first shot is the one the record holds: the one in view nearest the
  crosshair, who stays while he is seen even if another comes nearer. A shot at another is
  measured to him all the same, and the record cannot tell how often that happens. Where
  the next row holds another enemy, 2 per cent of professionals' first shots and fewer of
  the others', the shot's own row counts alone.
- `crouch presses, no enemy` counts the key, not the crouched state: a tap too short
  to crouch counts too. Professionals press it 13 times a minute and are crouched 8.6
  times. People differ much, so only a number outside their range says anything.
- `looks held over 2 s` tells how much of the time in which the view rests belongs to
  long looks. The median length of a rest is left out: it is three or four rows, 0.13 to
  0.15 s, for bots and people alike, and about four in ten rests last only one or two.

With `--maps`, a folder with each map's `.bsp`, `.nav` and `.bbthreat`, three more
rows tell whether the view clears the angles, the way a spectator would judge it:

```sh
python3 tools/botbrain_tells.py --people people.json --maps maps/ --presence presence/ --by-map \
    ~/BotBrainData/measure/new ~/BotBrainData/measure/old
```

- `likely places checked`: the threat map names the places where enemies are first seen
  from each area. Whenever one of them comes into the open, at least 200 units away and
  with no enemy known, the view should pass within 15 degrees of it between half a second
  before and a second after. Each place weighs as many first sights a minute as the threat
  map gives it, times the share of rounds with an enemy near it at that time, from the
  `.bbpresence` file; without that file the time of the round does not count.
- `likely place, off as it opens`: how far from the crosshair such a place is at that
  moment, the median. People have mostly turned toward it before they step out.
- `backing into unchecked places`: the share of the time moving, with no enemy known, in
  which such a place lies in the open within 60 degrees of the way, over 90 degrees from the
  view, and was not looked at for 3 s. It need not be walking backwards: running sideways or
  with the view turned away counts too.

One bot is 17 points apart on two maps, and those measured in December 2026 at most 14 on one
map. So these three rows are means over the maps that every column has, each map counting the
same; their error is that of the maps' own means, and the range of people the mean of
the maps' ranges. The line below the table names the maps, those left out, and the columns that
lack them. `--by-map` prints every map, and `--json` holds them with the number of recordings.
The other rows are still means over all recordings of a column, whatever their maps: to read
them together with these, compare games on the same maps.

**Better is toward people's range, not more.** A senseless view does well on the first row.
Laid on the ways of the newest bots below, a view that only spins, half a turn a second,
checks more than professionals do, and the bots' own view with a sweep of 45 degrees to
both sides added every second about as much as they or more:

| de_dust2, de_inferno, de_nuke, de_train | The bots' own view | Spinning | With a sweep |
|---|---:|---:|---:|
| `likely places checked` | 70, 70, 53, 56 | 82, 84, 74, 80 | 80, 78, 72, 76 |
| `likely place, off as it opens` | 26, 18, 31, 27 | 92, 89, 91, 89 | 43, 39, 43, 42 |
| `backing into unchecked places` | 3.8, 2.2, 2.3, 1.7 | 7.7, 7.2, 4.8, 6.0 | 3.6, 2.2, 2.3, 1.9 |
| `view back and forth` | 17, 19, 21, 17 | 0, 0, 0, 0 | 121, 120, 121, 121 |

(Seven games a map; two standard errors are at most 3.4 points in the first two rows and 0.7
in the others.) So a bot clears its angles better only if these move together:

- `likely places checked` rises toward people's range;
- `likely place, off as it opens` falls toward theirs: a view that sweeps over the place
  afterwards does not do this, one that is there in time does;
- `view back and forth` does not rise above theirs. A steady spin has none, so this row alone
  does not find it;
- `speed, no enemy` does not fall: who stands still opens few places.

Bots of December 2026 beside the people of the list, without the lookout rule, in games of
20 minutes: `rates-20`, the newest policy, and `calm-20`, an earlier one with an earlier server
module and other settings. Two standard errors, and the number of games or recordings:

| | `calm-20` | `rates-20` | Professionals | Public players |
|---|---:|---:|---:|---:|
| `likely places checked`, de_dust2 | 67.3 +- 2.4 (7) | 69.9 +- 3.0 (7) | 79.2 +- 4.1 (21) | 82.3 +- 2.6 (23) |
| de_inferno | 68.5 +- 1.9 (7) | 70.3 +- 1.7 (7) | 72.9 +- 7.8 (9) | 83.7 +- 7.1 (5) |
| de_nuke | 53.6 +- 3.1 (7) | 52.8 +- 1.7 (7) | 73.7 +- 14.6 (4) | 63.5 +- 7.9 (2) |
| mean of the three | 63.1 +- 1.4 | 64.4 +- 1.3 | 75.2 +- 5.7 | 76.5 +- 3.6 |
| de_train | - | 56.0 +- 2.4 (7) | - | - |
| `likely place, off as it opens`, de_dust2 | 26.7 +- 1.2 (7) | 25.6 +- 2.1 (7) | 18.1 +- 4.3 (21) | 17.4 +- 5.8 (23) |
| de_inferno | 16.5 +- 0.7 (7) | 17.6 +- 0.6 (7) | 20.3 +- 7.0 (9) | 13.3 +- 6.2 (5) |
| de_nuke | 30.0 +- 2.3 (7) | 31.4 +- 1.7 (7) | 15.4 +- 4.6 (4) | 20.4 +- 7.4 (2) |
| mean of the three | 24.4 +- 0.9 | 24.9 +- 0.9 | 17.9 +- 3.1 | 17.0 +- 3.7 |
| de_train | - | 27.2 +- 1.9 (7) | - | - |
| `backing into unchecked places`, de_dust2 | 4.3 +- 0.5 (7) | 3.8 +- 0.4 (7) | 3.5 +- 1.0 (21) | 2.6 +- 0.8 (24) |
| de_inferno | 2.0 +- 0.3 (7) | 2.2 +- 0.3 (7) | 1.3 +- 0.6 (10) | 1.0 +- 0.4 (10) |
| de_nuke | 3.1 +- 0.4 (7) | 2.3 +- 0.3 (7) | 1.0 +- 0.3 (5) | 0.7 +- 0.5 (3) |
| mean of the three | 3.1 +- 0.2 | 2.8 +- 0.2 | 1.9 +- 0.4 | 1.4 +- 0.3 |
| de_train | - | 1.7 +- 0.3 (7) | - | - |

No difference between the two is shown in the first row, 1.2 +- 1.9 points. The newest swings
its view back more often on these three maps, 18.7 +- 0.3 times a minute against 11.1 +- 0.3
and the 9.2 +- 0.8 of the held-out professionals below, which may help it in that row.

The list has few people on de_inferno and de_nuke and none on de_train. More professionals are
among the recordings that were held out of training, `split/valid` and `split/test` of the
library of December 2026. All of the servers' map versions were taken, 170, none of them in
the list or in any training set:

| | `rates-20` | Held-out professionals | Recordings, matches |
|---|---:|---:|---:|
| `likely places checked`, de_dust2 | 69.9 +- 3.0 | 76.7 +- 3.3 | 42, 33 |
| de_inferno | 70.3 +- 1.7 | 78.7 +- 2.3 | 37, 28 |
| de_nuke | 52.8 +- 1.7 | 67.9 +- 3.4 | 44, 34 |
| de_train | 56.0 +- 2.4 | 74.3 +- 3.2 | 47, 35 |
| `likely place, off as it opens`, de_dust2 | 25.6 +- 2.1 | 17.7 +- 3.1 | |
| de_inferno | 17.6 +- 0.6 | 14.8 +- 2.0 | |
| de_nuke | 31.4 +- 1.7 | 20.4 +- 1.7 | |
| de_train | 27.2 +- 1.9 | 19.0 +- 1.7 | |
| `backing into unchecked places`, de_dust2 | 3.8 +- 0.4 | 3.3 +- 0.8 | |
| de_inferno | 2.2 +- 0.3 | 1.7 +- 0.3 | |
| de_nuke | 2.3 +- 0.3 | 1.2 +- 0.2 | |
| de_train | 1.7 +- 0.3 | 1.2 +- 0.3 | |

This made it, with the recordings listed as `pro` and an empty `public` in a list like
`people.json`:

```sh
build/demo2snap/demo2snap --play library/snaps/<sha1>.bbsnap maps/ held-out/<sha1>.bbplay   # for each
python3 tools/botbrain_tells.py --people held-out/people.json --maps maps/ --presence presence/ --by-map \
    --json held-out.json ~/BotBrainData/measure/rates-20
```

On each map two to eleven recordings have too few places for the first two rows. Several come
from one match; counted by match, no figure moves by more than 1.1 and no error grows by more than
0.1. 38 are by people who also have a recording in the list, from other matches; without them
the first row moves by at most 1.1 points.

What this shows:

- These two bots check fewer likely places than professionals on all four maps: 7 to 8 points fewer on
  de_dust2 and de_inferno, 15 to 18 on de_nuke and de_train. An earlier one, with the lookout rule on, checked
  more: 74.0, 73.7, 67.0 and 61.9 in 7 games a map, which on de_dust2 and de_nuke is not shown to differ from
  professionals. The policy of calm-20 with the rule on had 75.7, 72.7, 64.4 and 64.8; its server module and
  other settings differ too, so this does not show that the rule is the cause. As such a place opens it is
  also farther from their crosshair, by 3 to 11 degrees.
- Backing into unchecked places is commoner than among professionals on de_nuke, about twice,
  and on de_inferno, by a third to three quarters. On de_dust2 and de_train it depends on
  the threat map: a difference shows on de_dust2 only with the map made from the training recordings alone
  (below), on de_train only with the game's.
- Why bots check less is not known. In replays along people's ways a stronger pull toward likely
  places raised the share by 3 to 5 points (standard errors 0.9 to 1.2; 39 public and 56 professional
  recordings), in an earlier run by -1 to 5, with or without a memory of what was looked at, so
  nothing shows that a missing memory is the cause. Nor is it known how much the lookout
  rule did: six games of 8 minutes that differ in it alone gave 73.2 with it (two games) and
  70.6 without (four) on de_dust2 and de_inferno, while two games of one setting on one map were
  up to 7 apart.

Limits: play records name no team, so it is taken from the spawn point nearest to where
a life begins, and a life that begins farther than 400 units from all of them is left out.
They hold neither teammates nor what these call out, so a place a teammate watches counts
as well. The game's threat maps were made from recordings that include those of the people compared
with, also the held-out ones. With threat maps made from the training recordings alone the gap
to the held-out professionals stays: 8.5, 10.0, 17.7 and 18.1 points in the order of
the table. A recording with fewer than 30 such places shows none of the first two rows.

Maps without the files are named below the table. Files that the game would refuse are an
error: tables of the wrong size, with values that cannot be, or made for another version of the
`.bsp` or another mesh, and maps and meshes that are damaged. 28 games and the 74
people of their maps take 23 s; nothing is written but what `--json` asks for.

#### How bots get through doors

`tools/botbrain_doors.py` counts how much players hold each other up at openings, in the play
records of whole games. It judges self-play with `bot_brain_place_costs`, and nothing in it
comes from that cost:

```sh
python3 tools/botbrain_doors.py --maps ~/BotBrainData/maps ~/BotBrainData/measure/new ~/BotBrainData/measure/old
```

Each folder is a table with a column for each map. `--maps` holds each map's `.bsp` and `.nav`,
from which the tool finds the openings by itself: ground where a body has under 100 units from
wall to wall and can go on 64 to both sides, and 64 units around it. 28 games take about half a
minute. A folder of `demo2snap`'s `.bbsnap` files gives people's figures. In a player's own
recording only that player counts, and files that show hardly any teammates are left out.

All four maps, each value with its standard error over games or recordings. The bots are the 28
games of a round of self-play, the public players 57 recordings of their own from public
servers, and the last column 15 HLTV recordings of a public server, all on de_dust2:

| | Bots | Professionals | Public | HLTV, de_dust2 |
|---|---|---|---|---|
| games, minutes alive | 28, 3503 | 198, 2787 | 57, 722 | 15, 5574 |
| slow together, under 60, % of life | 0.60 +- 0.09 | 0.07 +- 0.01 | 0.08 +- 0.02 | 0.04 +- 0.01 |
| slow together, 60 to 130, % of life | 0.59 +- 0.06 | 0.19 +- 0.02 | 0.20 +- 0.05 | 0.07 +- 0.02 |
| slow together, under 130, % of life | 1.19 +- 0.13 | 0.26 +- 0.03 | 0.28 +- 0.07 | 0.11 +- 0.02 |
| slow together, 130 to 200, % of life | 0.59 +- 0.08 | 0.21 +- 0.04 | 0.25 +- 0.08 | 0.06 +- 0.01 |
| hold-ups of a second, a player in 10 min | 1.68 +- 0.18 | 0.37 +- 0.05 | 0.43 +- 0.13 | 0.15 +- 0.03 |
| passes, a player a min | 1.94 +- 0.14 | 2.81 +- 0.11 | 2.63 +- 0.24 | 1.40 +- 0.05 |
| lost in a pass, alone, s | 1.63 +- 0.11 | 0.92 +- 0.03 | 1.07 +- 0.08 | 0.69 +- 0.03 |
| lost in a pass, with company, s | 1.96 +- 0.15 | 0.94 +- 0.06 | 0.95 +- 0.16 | 0.74 +- 0.06 |
| passes with 2 s lost, % of passes | 26.1 +- 1.5 | 12.0 +- 0.5 | 13.6 +- 1.1 | 8.2 +- 0.4 |

- `slow together` is a player under 100 units/s at an opening whose nearest slow teammate is so
  far away. If the row from 130 to 200 rises as those before it fall, bots only stop a step
  farther back.
- `lost in a pass` is the time from coming into an opening to leaving it at least 96 units on,
  less what running straight at 250 units/s takes, at most 10 s. `With company` had a teammate
  within 130 units meanwhile. Bots lose 0.7 s more than professionals even alone, and most
  passes are made alone, so over all passes company is the smaller part of what they lose, and no cost for being
  near a teammate can mend the rest. In a single pass on de_dust2 and de_inferno, though, a teammate nearby
  costs a bot about 0.9 and 1.4 s more: read this row map by map.
- Compare the same maps, as they differ more than sets do: `slow together, under 130` is 0.70
  on de_inferno and 1.73 on de_train. Sets of bots differ too: another of 21 games on three
  maps had 0.93 +- 0.09 where these had 1.0 there.
- It counts all that a bot does, also what a rule makes it do, and it does not leave out fights,
  for bots or people. Life counts from 300 units away from where it began, not from a time in
  the round.
- A recording shows only what the server sent its player, and people's come from other games and
  years than the bots'. The errors say how much games differ, not that.

### Watching bots and players

Some public servers offer HLTV recordings of whole games, which hold every player but
only what a spectator sees: places, view angles and crouching, about 19 times a second.
`tools/botbrain_spectator.py` brings them and play records to one form, so that bots
can be compared with these players. `from_play` reads a `.bbplay` and `from_snapshot`
the `.bbsnap` that `demo2snap` makes of an HLTV recording. Both return the map and rows
every 0.05 s, which go through the detector's windows with the column lists in
`GROUPS`:

- movement: speeds along and across the view, vertical and over the ground, and
  crouching;
- turning: the turn rates and the pitch;
- everything: both.

Everything but crouching is worked out from places and angles, even where a play record
holds it exactly:

- **Speeds and turn rates** are what changed within 0.2 s around a row, with straight
  lines between the samples. A person's commands reach the server early or late, so a
  steady run looks uneven from one HLTV frame to the next: half the steps are more than
  about 14 per cent off. Bots' commands run with the server's frames. The table shows how
  well movement told play records from the same play written as HLTV would, with its
  spacing, rounding and such delays, by the time that speeds are taken over:

  | Delays | 0.05 s | 0.1 s | 0.2 s |
  |---|---|---|---|
  | simulated, on the play of seven people | 0.82 | 0.67 | 0.50 |
  | taken from steady runs of real HLTV players, on people's play | 0.65 to 0.66 | 0.61 | 0.53 |
  | the same, on bots' play | 0.71 to 0.72 | 0.63 to 0.64 | 0.52 to 0.53 |
  | none, on bots' play | 0.72 to 0.73 | 0.57 to 0.58 | 0.51 to 0.52 |

- **Yaw** is not in a play record. Its rates tell how the view turned, and the angle
  between the way from row to row and the velocity along and across the view tells from
  where. Against the views in people's own recordings half the rows are within 0.2
  degrees and 95 per cent within 1.3.
- **A life** ends at death, a change of team or a step of more than 70 units; HLTV keeps a
  dead player's last place. It has rows once the player has gone 16 units at one go, as a
  play record's does, so that waiting for the round is in neither. More than 0.1 s
  without a sample ends a run of rows but not the life: none is made across such a gap,
  and who had set off before it has rows again right after, standing or not.
- **Crouching** is the same flag of the server in both. In 14 professional recordings
  the recorders crouched 8.2 times a minute by their own flag, and the others 7.1 times
  by the flag that spectators get.

The forms agree on real play too: 12 professionals' play records and the players they
saw in the same matches, cut to HLTV's spacing, were told apart with 0.52 for movement,
0.52 for turning and 0.53 for everything.

What still differs between a play record and HLTV:

- HLTV's angles of people hold the kick of the weapon, a play record's do not. That
  alone was told with 0.54 for turning after 3000 steps; movement does not notice. Its
  angles of bots hold no kick. The server adds it to a player's angles unless his
  `fixangle` is set. Every spawn sets that, and only the next message to the player
  clears it, but bots get no messages. In the game below, with the trigger held and the
  view still, HLTV's pitch was within 0.02 degrees of the command's in nine rows of ten.
- Bots cover about 4 per cent less ground than their speed says, as the game rounds the
  time of a command down to whole milliseconds: 0.960 of it at timescale 1 and 0.956 at
  timescale 4, people 0.998. Here speeds come from places, so bots look as slow as they
  are. In people's play a copy 4.5 per cent slower was told with 0.58 to 0.59 for movement
  after 3000 steps.

The two forms agree on a real game recorded both ways, by the server and by an `hltv`
proxy, with ten bots and ten minutes in common. They were told apart with 0.506 for
movement, 0.501 for turning and 0.500 for everything. Each file held at least 99.9 per
cent of every player's rows of the other, and the mean speed was 0.06 units/s lower in
HLTV's. The game was one of bots, so it says nothing of people's delays and kick.

To repeat it, let a copy of the [server folder](#measuring-bots) play 12 minutes at
timescale 1. Start the proxy 45 s after the server and stop it after 600 s, before the
server ends. Its `delay` must be 0, as a delay shifts the times it writes:

```sh
cp -R build/measure-server build/both-server
python3 tools/botbrain_measure.py run --server build/both-server --out both \
    --maps de_dust2 --games 1 --minutes 12 --timescale 1 --ports 27300 &
sleep 45
(cd build/both-server && (sleep 600; echo stoprecording; sleep 3; echo quit) |
    ./hltv -port 27305 +delay 0 +connect 127.0.0.1:27300 +record both)
```

The proxy leaves `both-<date>-de_dust2.dem` in the copy's `cstrike`, the server
`both/de_dust2-0.bbplay`. Then, with these as `game.dem` and `game.bbplay`:

```sh
build/demo2snap/demo2snap game.dem game.bbsnap
python3 tools/botbrain_spectator.py game.bbplay game.bbsnap
```

This compares the rows of the same player at the same time. It prints:

- how long both files recorded. Only this time counts, so one may begin later. With less
  than five minutes it warns: in games of three to four minutes a copy 4.5 per cent
  slower was told with 0.547 to 0.577, no more than about the limit;
- which share of each file's rows the other holds, and the lowest of any player, by his
  slot. Rows that one file lacks are not scored, so nothing else would show that HLTV
  lost, say, everyone who crouched. Under 95 per cent the files are refused, whether of
  all rows or of one player's; up to 30 rows of a player, 1.5 s, may be missing whatever
  their share. Sound copies held 99 per cent of all rows, faulty ones 90 at most;
- how well the detector tells the two files apart, which should be no more than 0.55;
- how the rows differ: the mean of HLTV's less the play record's, and the size of the
  differences. Read the mean speed as well as the scores: a copy 3 per cent slower
  scores about 0.54 to 0.56, right at the limit, but its mean shows that it is always
  slower.

A run of rows ends for both files where it ends in either, so that no moment trains the
detector in one and is scored in the other.

The network trains for the detector's 3000 steps here, not for the 300 of the next
section. In simulated copies with HLTV's delays and 115 minutes alive that told one 4.5
per cent slower with 0.59, and a sound one with 0.52 to 0.53. After 300 steps uneven
timing goes nearly unnoticed: with speeds over 0.05 s the first row of the table above
falls from 0.82 to 0.54.

#### Players of a public server

A list of people may hold HLTV recordings of a map as a third kind, `watched`, whose
entries have `bbsnap` in place of `bbplay`. `report` of
[`botbrain_measure.py`](#measuring-bots) then scores bots against them too. To make
such a list, convert each recording, take an excerpt, and add the folder of excerpts to
a list that has the other kinds of the map:

```sh
build/demo2snap/demo2snap match.dem match.bbsnap
python3 tools/botbrain_spectator.py excerpt match.bbsnap people/watched/<sha1>.bbsnap
python3 tools/botbrain_spectator.py people --people people/people.json --watched people/watched \
    --out people/people-watched.json
```

- `excerpt` takes at most 20 minutes of living play: whole lives, one from each player
  slot in turn, each slot's drawn at random but the same every time. A recording with less
  than 30 minutes is refused by name: servers stand empty at night. The excerpt is a
  snapshot file itself, so what a spectator sees is worked out anew at each reading, for
  people as for bots.
- `people` leaves the given list as it is and writes another with the same other entries
  and a digest of its own, so scores of the two lists cannot be compared. The folder
  holds a `<sha1>.bbsnap` for each recording, named by the SHA-1 of the demo, and a
  `sources.tsv` as for the other kinds. A map needs two recordings. The digest is of the
  excerpts as they were then, and no later reading checks them: after changing one, make
  the list anew.

Look at the recordings first. Two that overlap in time would put one moment on both
sides, which the tool does not notice. Compare fast runs and falls with professionals'.

The detector works as on play records, with these differences: the columns are those of
`GROUPS` in `botbrain_spectator.py`; there is one kind of people; every recording gives
as many windows as the shortest one, spread evenly over it; and the network trains for
300 steps, not 3000. Every other recording trains and the rest are scored.

**Why 300 steps.** With 3000 the network learns the few lives of one game by heart. Told
by movement, a game of bots with 31 minutes alive and five held-out recordings of the
server cut to its length got:

| Steps | Bots, unseen windows | Bots, windows trained on | People, unseen windows |
|---|---|---|---|
| 100 | 0.65 | 0.76 | 0.49 |
| 300 | 0.65 | 0.82 | 0.48 |
| 1000 | 0.62 | 0.91 | 0.48 |
| 3000 | 0.57 | 0.97 | 0.47 |

**Halves are split by recording, not by person.** The same people play on such a server
day after day, and nobody is identified here. So some people train the network and are
scored by it as well, in other recordings. It may know them, which makes them easier to
tell from bots, and makes a held-out recording of the server look more like the others
than a stranger's would. A score says how bots differ from this server's regular
players, not from people at large.

The list of December 2026 holds 28 recordings of de_dust2 on one public server, from ten
days, each of about an hour, with 544 minutes in the excerpts. Three more were refused,
with 4, 8 and 23 minutes of play. No two overlap. Fast runs and falls are
as in professionals' recordings, so the server changes neither speed nor falls. What was
scored against them:

| As one game | Minutes alive | Movement | Turning | Everything |
|---|---|---|---|---|
| five recordings against the other 23, eight choices | 97 | 0.49 (0.46-0.52) | 0.49 (0.47-0.51) | 0.49 (0.47-0.55) |
| the same, cut to a short game | 34 | 0.48 (0.45-0.52) | 0.51 (0.48-0.55) | 0.50 (0.45-0.57) |
| bots, one short game at timescale 4, four seeds | 31 | 0.65 (0.64-0.66) | 0.64 (0.64-0.65) | 0.69 (0.68-0.71) |
| **bots, whole games at timescale 1, four games** | 121-127 | 0.72 (0.71-0.73) | 0.71 (0.70-0.73) | 0.78 (0.77-0.80) |
| bots, whole games at timescale 4, twelve games | 115-130 | 0.72 (0.70-0.75) | 0.72 (0.71-0.73) | 0.78 (0.76-0.80) |
| five public players' own recordings, five choices | 49-91 | 0.73 (0.63-0.78) | 0.61 (0.54-0.65) | 0.73 (0.67-0.78) |
| nine public players' own recordings, four choices | 98-149 | 0.73 (0.68-0.79) | 0.58 (0.56-0.60) | 0.71 (0.68-0.76) |
| five professionals' own recordings, five choices | 62-77 | 0.70 (0.63-0.75) | 0.60 (0.58-0.63) | 0.70 (0.63-0.73) |
| nine professionals' own recordings, four choices | 143-165 | 0.69 (0.67-0.71) | 0.60 (0.59-0.61) | 0.69 (0.67-0.70) |

Each cell is the mean and, in brackets, the lowest and highest score.

**What it says of today's bots**, in whole games of December 2026. In movement they are
about as far from this server's regular players as other people are. In turning they are
clearly further away than any people here. The held-out recordings of the server score
0.49 in both.

**Reading a score.**

- Compare it with the mean of the held-out recordings at the same length, and only
  upwards. A score below 0.5 is no sign of a difference: a game trains the network with
  the first 70 per cent of each life and is scored on the rest, which pushes people
  against people to a little under 0.5.
- Compare games only at about equal minutes alive, as the score grows with them. Of one
  game of bots at timescale 4, the first 3, 5 and 10 minutes and the whole 20, with 21,
  34, 61 and 120 minutes alive, got 0.64, 0.67, 0.69 and 0.72 for movement.
- The `+-` of a report comes from the spread between games. It leaves out which
  recordings the list has and which of them train: with the 28 put in twelve other
  orders, one game's movement score varied by 0.02 with 31 minutes alive and by 0.01 with
  120 (two standard deviations). More games do not make that smaller. It cancels only
  between sets scored with one list.
- For whole games on de_dust2 the timescale hardly matters: 1 and 4 gave the same scores.
  Other maps and timescales were not compared.
- Bots cover 4 per cent less ground than their speed says, at either timescale. With
  their speeds multiplied by what is missing, the games at timescale 1 got 0.69 for
  movement instead of 0.72, so the lost ground is a small part of the difference.
- Other people's own recordings crouch more often than this server's players, among other
  things. They are shown to say how far people differ from people.
- In turning, 0.52 comes from the kick of the weapon alone, which HLTV's angles of people
  hold and play records do not. It is part of every row but the first two. Recording bots
  through HLTV would not remove it, as their angles hold no kick there either.

The games at timescale 1 were made and scored with:

```sh
python3 tools/botbrain_measure.py run --server build/measure-server --out ~/BotBrainData/measure/watched \
    --maps de_dust2 --games 4 --timescale 1
python3 tools/botbrain_measure.py report ~/BotBrainData/measure/watched \
    --people ~/BotBrainData/people/people-watched.json
```

### Measuring bots

`tools/botbrain_measure.py` plays games on local dedicated servers and prints one
table of how human the bots look and how well they play. Changes to the bots are
judged by it, against a baseline. It runs on macOS and Linux. Whether a person likes
the play more is asked by a [blind test](botbrain-blind-test.md).

1. Make a server folder: a runtime build with the game files from Steam, as for any
   dedicated server, whose `cstrike/game_init.cfg` holds `bot_enable 1`. Each map
   needs its `.bsp` and `.nav` in `cstrike/maps`. After a change copy the new game module
   into `cstrike/dlls`, on macOS after removing the old one, and the models into
   `cstrike/botbrain`.
2. Play the games, by default seven of 20 minutes on each of de_dust2, de_inferno,
   de_nuke, de_train and cs_italy, which takes about 50 minutes:

   ```sh
   python3 tools/botbrain_measure.py run --server build/measure-server --out ~/BotBrainData/measure/new
   ```

   How often hostages are touched varies so much between games that seven are too few:
   cs_italy gets 20 in every set. The 13 more take about 20 minutes:

   ```sh
   python3 tools/botbrain_measure.py run --server build/measure-server --out ~/BotBrainData/measure/new \
       --maps cs_italy --games 20
   ```

   If the row of touches still says `unclear`, give both sets more games with a higher
   `--games`, and report on both again. A set takes more games only from the server
   folder it was made with, as another has other checksums: keep that folder, or a copy.

3. Report on the baseline once, then on the new games against it:

   ```sh
   python3 tools/botbrain_measure.py report ~/BotBrainData/measure/baseline-c --people people.json
   python3 tools/botbrain_measure.py report ~/BotBrainData/measure/new --people people.json \
       --against ~/BotBrainData/measure/baseline-c
   ```

**Playing.** At most four servers run at a time, one on each of the ports 27300 to
27303 (`--ports` takes fewer), and they start 15 s apart, as Steam's start-up races
with servers that start together. A server that does not start is tried four times. A
port in use is refused; when another program takes one during the run, the other ports
play on, and the run ends with an error that names it. Only servers that the run
started are ever stopped. Settings are ten bots, `bot_brain 2`, 3 s of freeze time,
rounds of 2 minutes and no submachine guns, shotguns or machine guns, in `SETTINGS` of
the tool; `--set cvar=value` changes them, and `--minutes`, `--games`, `--maps` and
`--timescale` (4) the rest. A game's length is counted by the game's own clock. Each
game leaves `<map>-<n>.log`, `<map>-<n>.bbplay` and, last, `<map>-<n>.json` with its
settings, the commit of the checkout the tool is in (`+` when files were changed) and
of the engine, checksums of `hlds` and all libraries beside it, the game modules,
models and map files, `game_init.cfg` and `BotProfile.db`, the processor time and the
game's seconds. The commit says nothing about when the server folder was made; the
checksums do. The same command goes on where an earlier one stopped, plays unfinished
games anew, and with a higher `--games` adds some. It refuses a folder with games of
another setup, and begins no more games once any of these files in the server folder
changes. Games made before the tool looked at `game_init.cfg` and `BotProfile.db` lack
their checksums: that counts as unknown, not as another setup, both here and in a
report.

**Reporting.** `report` names the games that do not count and why: one that is not
finished or shorter than asked, whose log shows no learned bots, or fewer than 94 % of
the decisions that a side's model makes in the time its bots lived (30 of 32 a second, or
of the `decision-rate` in the settings; both are in the lines of
[`bot_brain_nav_log`](#looking-at-it)), one in which fewer bots than `bot_quota`
played in any round after the first, and one whose play record does not cover it. The
server does not tell when it fails to write a record, so the record must begin and end
within 30 s of the game and hold at least 80 % of the seconds that the log says bots
lived; whole ones hold 96 to 99 %. It must also hold as many bots as the `round` lines
tell of. Of games with `bot_type bbot` those do not count whose log tells no
[skill](#skill) for one of the sides, or `settle 0`, as with a game module that knows no bbots
or with learned bots that ZBot drives, or says that a skill line was refused and the built-in
values apply. What counts is the skill that each bot has at the log's `round` lines: with
`bot_difficulty_t` a terrorist joins with the other side's and has its own once it spawns.
A map without people gets every row but the detector's. The report goes to
`report.json` in the folder of games, which `--against` reads of the other folder;
nothing else there changes. Keep every `.bbplay`: when the people change, both folders
have to be reported on again, and `--against` refuses reports with other people. While
it scores, `report` holds `~/BotBrainData/evaltools/out/analysis.lock`, so that one
analysis runs at a time; a killed one leaves that folder behind.

| Row | What it counts |
|---|---|
| Told by movement, turning, everything | [the detector](#telling-bots-from-people)'s scores, the mean of single games' |
| Watched by movement, turning, everything | the same, [as a spectator sees them](#players-of-a-public-server), against a public server's players |
| Bombs planted a round, defused a plant | `Planted_The_Bomb` and `Defused_The_Bomb` in the server's log, on `de_` maps |
| Rounds out of time | `Target_Saved` and `Hostages_Not_Rescued` |
| Hostages touched, rescued a round | `Touched_A_Hostage` and `Rescued_A_Hostage`, on `cs_` maps |
| Seconds stuck a bot-minute | the length of the stays in the `stuck` and `unstuck` lines, as `navtool summary` counts them, for each minute that bots lived |
| Kills a round and rounds won, by side | the log; teammates killed and suicides do not count |
| Server CPU | the server's processor time for each second of the game, with about 1 s for its start |
| Time standing | rows of the play record below 20 units/s |
| Units walked a living minute | the mean speed over the ground |
| Spins a bot-hour | turns of 360 degrees or more one way within 1 s |
| First sight to first shot | the median time from an enemy coming into view, after 0.5 s without one, to the first attack while one stays in view; a mean over games |
| First shot, lost ones too | the mean time from the same first sight to the first attack, counting also enemies who leave the view before one, [as for turns](#turns-onto-enemies) |
| First sight to within 2 deg | the mean time from the same first sight until his head is within 2° of the crosshair, [for turns of 10 to 45°](#turns-onto-enemies) |
| Turn onto an enemy | the mean speed over the last of those turns, from 10 to 2° off |

Rounds are the `Round_Start` lines. Rows from the play record leave out a game's first
10 s, as the detector does. Learned bots covered about 4 per cent less ground than their
speed said, at `-timescale` 1 as well as 4, until the adapter
[made up for the time](#in-the-counter-strike-server) that the game rounds off their
commands: the units walked, a mean speed, did not show it. Compare games of one
timescale all the same.

Every row is shown for each map and as the mean over the maps. The mean of all rows
but the hostages' leaves `cs_` maps out when there are others, and defusals are pooled
over the maps, being rare. `+-` is two standard errors from the spread between the
games of each map, which takes three. With `--against`, only maps that both sets have
count, and each row of the mean says:

- `ok`: the detector's score is at most 0.02 (movement) or 0.03 (turning, everything)
  above the baseline's, or another row is no worse than it by more than the spread of
  the difference.
- `worse`: it is, and by more than the spread. Defusals and rescues below half
  the baseline's are worse whatever the spread.
- `unclear`: there are fewer than three games on a map; a score is over
  its limit by no more than chance could make it; the spread of hostage touches
  is over a third of the baseline's touches, so more games are needed; or a row without a
  limit changed by more than its spread. Those rows are kills, rounds won, standing,
  distance, spins, the two of the first shot and the two of turns onto enemies.

The rows "watched by" are there only for maps whose people include spectators'
recordings, and get no verdict: they say how far bots are from that server's regular
players. In movement other people score about as high as bots do, so a high score there
does not show that bots move unlike people. Compare them only between games of about
equal minutes alive. For games at another timescale than 1 the report warns, although
whole games on de_dust2 scored alike at 1 and 4. The people's kick of the weapon alone
gives 0.52 in "watched by turning", which the report says as well.

Only `ok` meets the design's limit. `unclear` does not pass: it asks for more games.

The table judges 21 rows at two standard errors, so in each report about one passes its
spread by chance and may say `unclear` or `worse` for nothing.
Read the detector's rows against the baseline, not against 0.5: one person alone
scores as high as today's bots do. The scores of de_dust2 stand beside the mean,
because only there do all people play at the game's own speed.

For ZBot's own play run with `--set bot_brain=0`, and report with `--zbot` in place of
`--people`. The table then has only plants, defusals, kills and rounds won, a game is
refused only when it is unfinished or shorter than asked, and a row is `worse` when it
changed by more than its spread either way. ZBot plays at its easiest then, as the tool
leaves `bot_difficulty` at 0; `--set bot_brain=0 bot_difficulty=3` has it play at Expert.

A report made before a row was added lacks it, and `--against` refuses it: report on that
folder again. The games themselves stay as they are, and so do the other rows.

#### Turns onto enemies

Two rows tell how quickly a bot brings its crosshair onto an enemy. They are there for the
[skill](#skill) of bbots: from Expert to Easy the time must rise and the rate fall. The
time holds `reaction` and `settle`. The rate is mostly `settle`, but a long reaction lowers
it too: by a tenth in the made-up fights below, by a quarter or more where enemies are soon
lost. To see what `settle` does, compare with the same skill line at `settle 0.1`.

- **Which turns count:** those onto an enemy who comes into view after 0.5 s without one, as
  for the first shot, 10 to 45° off the crosshair, up and down included. Nearer is hardly a
  turn, and from further off `settle` does not act. A game on a bomb map has 110 to 130. The
  angle is to his head, where the policy aims.
- **When a turn ends:** at 2° off. From one row of the record to the next, 43 ms later, the
  view is taken to go straight and evenly, so a turn ends between two rows if the view
  comes within 2° there, also when it swings past him and both rows lie further off. The
  10° at which the rate begins are found in the same way.
- **Turns that are not finished:** four in ten. The enemy goes behind something or dies, the
  bot dies, or another enemy takes his place in the record, which does not name him: that is
  one who would have had to pass the bot at more than 800 units/s. Such a turn counts as
  under way for as long as it was followed, and from then on is taken to go on as those did
  that were still followed (Kaplan and Meier's estimate). Left out, it would make a slow bot
  look fast, since only its quick turns would remain.
- **The mean** counts no turn for more than 1 s, as few are followed for so long. A median
  would not do: at Easy fewer than half the turns may end.
- **The rate** is 8° over the mean time from 10 to 2° off, with turns not finished and long
  ones counted in the same way. All turns start at the same angle that way, and the reaction
  is over when most get there. A turn that never came within 10° does not count.

The angle at first sight matters little: in the [baseline](#the-baseline) turns from 10 to 20°
took 0.29 s, those from 30 to 45° 0.37 s, to the left 0.34 s and to the right 0.32 s.
In made-up fights with the baseline's policy, in an empty room without a game, the levels'
[built-in lines](#skill) gave the following, once with enemies who stayed in sight and once with
enemies who were lost at random, after 0.4 s on average:

| Level | To within 2°, s | the same, enemies soon lost | Turn, degrees/s | the same, enemies soon lost |
|---|---|---|---|---|
| Expert | 0.31 | 0.31 | 45.2 | 45.8 |
| Hard | 0.47 | 0.47 | 35.9 | 36.3 |
| Normal | 0.67 | 0.67 | 27.0 | 26.4 |
| Easy | 0.89 | 0.90 | 17.8 | 18.4 |
| `reaction 0.3` alone | 0.70 | 0.72 | 39.6 | 32.9 |
| `settle 0.3` alone | 0.60 | 0.63 | 19.8 | 19.8 |

The first shot has two rows. "First sight to first shot" leaves out the enemies who leave the
view before one, a third of all in the baseline, so there a slow bot looks faster than it is. "First
shot, lost ones too" has the same first sights and counts those as turns that are not
finished, for as long as the enemy stays in view, and no wait for more than 1 s. Judge levels
by this one. It is a mean with a limit, the other a median, so the two are not to be compared
with each other: the same bots have 0.245 s in the one and 0.106 s in the other. In the made-up
fights, with enemies who stayed and with enemies soon lost, in seconds:

| Level | Lost ones too | the same, enemies soon lost | First sight to first shot | the same, enemies soon lost |
|---|---|---|---|---|
| Expert | 0.19 | 0.20 | 0.17 | 0.17 |
| Hard | 0.29 | 0.30 | 0.30 | 0.25 |
| Normal | 0.41 | 0.44 | 0.39 | 0.39 |
| Easy | 0.57 | 0.59 | 0.55 | 0.47 |

#### Two levels against each other

`bot_difficulty_t` gives the terrorists [another level](#zbot-or-bbot). As one side of a map is
better than the other, the levels play two sets of games and change sides in the second:

```sh
python3 tools/botbrain_measure.py run --server build/measure-server --games 4 \
    --maps de_dust2 de_inferno de_nuke de_train --out ~/BotBrainData/measure/easy-t \
    --set bot_type=bbot bot_difficulty=1 bot_difficulty_t=0
python3 tools/botbrain_measure.py run --server build/measure-server --games 4 \
    --maps de_dust2 de_inferno de_nuke de_train --out ~/BotBrainData/measure/easy-ct \
    --set bot_type=bbot bot_difficulty=0 bot_difficulty_t=1
python3 tools/botbrain_measure.py share ~/BotBrainData/measure/easy-t ~/BotBrainData/measure/easy-ct
```

`share` prints the lower level's kills in both sets over all kills in both, for all maps and
for each, with two standard errors from the spread between games, and its share on each side.
It takes the levels from the settings the games were played with, so the order of the folders
does not matter. It counts the games that `report` would, on each map equally many of each
side, and names the others: one whose log tells no skill for a side, or of a refused skill
line, does not count. It refuses sets

- in which the levels did not change sides;
- in which any other setting or file differs between any two games. The commit may differ, a
  map's files are compared between the games of that map, and only `game_init.cfg` and
  `BotProfile.db` may have no checksum in some games;
- in which bots of both levels played with the same skill by the log, as when the game module
  does not know `bot_difficulty_t`. With `vary` too, a bot varies alike in every game.

It does not check that the skill in the log is the one that the lines ask for.

Four games a side on each of four maps tell the share to within about 2 points, as
[the four levels](#the-four-levels) showed. One game a side tells it to within about 4.5.

#### The baseline

Today's learned bot, measured in December 2026. Changes to the bots are compared with it.
Older sets of learned bots are [not comparable with it](#how-well-a-measurement-repeats).

ZBot played two sets with `bot_brain 0`, on the same server folder as the older sets:

- **at its easiest**, `bot_difficulty 0`, the default. The baseline had it too, so in both
  sets every bot had a profile named Easy or Fair;
- **at Expert**, `bot_difficulty 3`, with profiles named Expert or Elite.

They still hold for today's ZBot. Its easiest set was played again with a game module that has
bbot in it (`levels/zbot`), and no row of the report changed by more than its spread. The
changes made since then leave ZBot's commands as they were.

The tool records `bot_difficulty` only when `--set` names it, and a report then says that
the sets differ: `bot_difficulty 3 against not set`. Leave it at 0 to compare learned bots
of `bot_type zbot` with the baseline.

The learned bot's policy does not read `bot_difficulty`, but with `bot_type zbot` the bot is
not independent of it. The setting picks its ZBot profile, which names the
[weapon](#weapons) it prefers and says how soon ZBot notices an enemy, and several rules ask
ZBot whether the bot fights or when it last saw one. How much this matters was not measured.

| Setup | |
|---|---|
| Commit | `e3a3e4ad` for the game module and the tool, `0702881d` for the engine; ZBot `533bae23` for the first two |
| Settings | the tool's own: ten bots, `bot_brain 2`, 3 s of freeze time, rounds of 2 minutes, no submachine guns, shotguns or machine guns, `-timescale 4`; `bot_difficulty` 0, its default, but 3 for ZBot at Expert |
| Games | 20 minutes each; 7 on each of de_dust2, de_inferno, de_nuke and de_train, 20 on cs_italy (ZBot 7 in either set) |
| Folders | `baseline-c`, `zbot` (at its easiest) and `zbot-expert` in `~/BotBrainData/measure`; the server folder is `servers/final` there |
| `dlls/mp.dylib` | `1df2511ce0f892973268ff7206be3359fff7b972d06cc74ed7c7e85b6eb3882b` |
| `botbrain/policy.bbmodel` | `c98d9877e15a4d291cd3d88c36c6583e6bdbf92d10ede61ce4311013583010e3` |
| `botbrain/coordinator.bbteam` | `d2ebfcab70a8c36a29c7920404b230c7a8437a1ac4bccabcfcef179f1354cd68` |
| Learned bots | the defaults of then: `bot_brain_onset 0.6`, `bot_brain_lookout 1`, all rules on, no looks, and grenades without presence or lead |
| `game_init.cfg` | `1bae5777593f0f3d540c184e6ed57b41ad5b39a0fc275ef461b832a0d504f98e` |
| `BotProfile.db` | `b1ee270d717d7bef6b2cd53e851cf1b558cd2ecdde89a4e45267481183673fba` |
| `maps/cs_italy.nav` | `fb0ef236abccb9440b57df0efe1fe3b334f4ebc7411d2304c4c3251f3c77ce83` |
| People, the list's digest | `f72d4a4f80ae2e6d5e06cad8f96c1e843f9e2006e16fd2949b0465bd39ac82b8` |

The checksums are SHA-256; the `.json` beside each game has those of the other files too.
cs_italy ships without a `.nav`. ZBot's own analysis made this one, which is kept in
`~/BotBrainData/measure/maps`: every set must use it.

Means over the maps, the hostages' rows over cs_italy alone:

| Row | Baseline | ZBot at its easiest | ZBot at Expert |
|---|---|---|---|
| Told by movement | 0.689 ± 0.007 | | |
| Told by turning | 0.773 ± 0.004 | | |
| Told by everything | 0.826 ± 0.006 | | |
| Bombs planted a round | 0.399 ± 0.053 | 0.703 ± 0.049 | 0.672 ± 0.054 |
| Bombs defused a plant | 0.318 ± 0.048 | 0.256 ± 0.064 | 0.107 ± 0.048 |
| Rounds out of time | 3.9 ± 1.5 % | | |
| Hostages touched a round | 0.535 ± 0.124 | | |
| Hostages rescued a round | 0.217 ± 0.088 | | |
| Seconds stuck a bot-minute | 3.08 ± 0.26 | | |
| Kills by CTs a round | 3.48 ± 0.17 | 2.84 ± 0.28 | 2.92 ± 0.21 |
| Kills by terrorists a round | 3.32 ± 0.18 | 3.61 ± 0.24 | 4.06 ± 0.16 |
| Rounds won by CTs | 50.9 ± 5.1 % | 36.7 ± 7.6 % | 27.5 ± 7.3 % |
| Rounds won by terrorists | 46.6 ± 5.3 % | 58.9 ± 8.0 % | 69.5 ± 7.2 % |
| Server CPU, ms a game second | 66.4 ± 2.1 | | |
| Time standing | 22.1 ± 0.5 % | | |
| Units walked a living minute | 7792 ± 68 | | |
| Spins a bot-hour | 1.01 ± 0.27 | | |
| First sight to first shot, s | 0.106 ± 0.006 | | |
| First shot, lost ones too, s | 0.245 ± 0.016 | | |
| First sight to within 2 deg, s | 0.331 ± 0.019 | | |
| Turn onto an enemy, deg/s | 43.7 ± 3.5 | | |

The detector's rows cover de_dust2, de_inferno and de_nuke, as there are no people of
de_train in the list. Movement alone scores 0.675, 0.709 and 0.683 there, turning 0.806,
0.805 and 0.708.

For ZBot the report prints only plants, defusals, kills and rounds won, although its logs
tell more. Counted in the same way from its seven games on cs_italy in each set, ZBot touched
2.48 ± 0.31 hostages a round and rescued 0.126 ± 0.181 at its easiest, and touched
1.66 ± 0.26 and rescued 0.058 ± 0.080 at Expert. When it played its easiest set again it
touched only 1.78 ± 0.50, so seven games do not tell this number well.

Sets do not show how strong bots are where both teams have the same ones. Kills and rounds
won show how the sides balance, so more of them for one side do not mean better bots, and
nothing here says how hard a level is for a person to beat.

Where today's bot is weak:

- It plants 0.399 ± 0.053 bombs a round, little more than half as many as ZBot at either
  setting: 0.703 ± 0.049 at its easiest and 0.672 ± 0.054 at Expert.
- It touches 0.535 ± 0.124 hostages a round, ZBot about three times as many or more in every
  set. Rescues show no such gap.
- It is stuck for 3.1 s of every minute it lives.
- On de_dust2 and de_inferno its turning gives it away more than its movement: 0.806
  against 0.675 and 0.805 against 0.709. On de_nuke the two are closer, 0.708 and 0.683.

#### How well a measurement repeats

Before the baseline the learned bot was measured twice with nothing changed in between: runs
A and B, in the folders `baseline-a` and `baseline-b`. Games, settings and maps were those of
the baseline. The game module (`mp.dylib` `34a06307`, commit `533bae23`) and the policy
(`d7c48bd7`) were older. Compare no later bot with them. They only show how much two sets of
the same bots differ, and what the two fixes since then changed:

- **Weapons:** the [policy](#learned-policy) had learned nothing useful for players whose weapon
  is not known. It now takes it for a rifle.
- **Clock:** a learned bot lost about 4 per cent of its time, and the adapter now
  [makes up for it](#in-the-counter-strike-server).

| Row | Run A | Run B | B less A | Baseline less A |
|---|---|---|---|---|
| Told by movement | 0.696 ± 0.006 | 0.700 ± 0.006 | +0.005 ± 0.008 | -0.007 ± 0.009 |
| Told by turning | 0.771 ± 0.005 | 0.768 ± 0.004 | -0.003 ± 0.006 | +0.002 ± 0.006 |
| Told by everything | 0.826 ± 0.006 | 0.823 ± 0.006 | -0.003 ± 0.008 | -0.000 ± 0.009 |
| Bombs planted a round | 0.375 ± 0.038 | 0.339 ± 0.052 | -0.037 ± 0.064 | +0.024 ± 0.065 |
| Bombs defused a plant | 0.306 ± 0.074 | 0.392 ± 0.081 | +0.086 ± 0.109 | +0.012 ± 0.088 |
| Rounds out of time | 3.5 ± 1.7 % | 3.6 ± 1.6 % | +0.1 ± 2.4 % | +0.4 ± 2.3 % |
| Hostages touched a round | 0.611 ± 0.141 | 0.588 ± 0.129 | -0.023 ± 0.191 | -0.077 ± 0.188 |
| Hostages rescued a round | 0.164 ± 0.086 | 0.165 ± 0.071 | +0.000 ± 0.112 | +0.052 ± 0.123 |
| Seconds stuck a bot-minute | 3.22 ± 0.23 | 3.31 ± 0.27 | +0.10 ± 0.36 | -0.14 ± 0.35 |
| Kills by CTs a round | 3.38 ± 0.16 | 3.47 ± 0.17 | +0.09 ± 0.23 | +0.09 ± 0.23 |
| Kills by terrorists a round | 3.17 ± 0.17 | 3.04 ± 0.18 | -0.13 ± 0.24 | +0.16 ± 0.25 |
| Rounds won by CTs | 52.6 ± 5.1 % | 53.1 ± 5.1 % | +0.5 ± 7.2 % | -1.7 ± 7.2 % |
| Rounds won by terrorists | 45.6 ± 5.1 % | 43.1 ± 5.0 % | -2.5 ± 7.1 % | +1.0 ± 7.3 % |
| Server CPU, ms a game second | 64.3 ± 1.0 | | | +2.1 ± 2.4 |
| Time standing | 22.3 ± 0.5 % | 22.3 ± 0.6 % | +0.0 ± 0.8 % | -0.2 ± 0.7 % |
| Units walked a living minute | 7925 ± 79 | 7930 ± 96 | +5 ± 124 | -132 ± 104 |
| Spins a bot-hour | 2.66 ± 0.89 | 2.36 ± 0.54 | -0.30 ± 1.04 | -1.65 ± 0.93 |
| First sight to first shot, s | 0.127 ± 0.006 | 0.116 ± 0.007 | -0.011 ± 0.009 | -0.020 ± 0.008 |
| First shot, lost ones too, s | 0.284 ± 0.013 | 0.267 ± 0.012 | -0.017 ± 0.018 | -0.039 ± 0.021 |
| First sight to within 2 deg, s | 0.367 ± 0.014 | 0.358 ± 0.019 | -0.009 ± 0.024 | -0.036 ± 0.024 |
| Turn onto an enemy, deg/s | 40.1 ± 2.0 | 40.9 ± 2.3 | +0.8 ± 3.1 | +3.6 ± 4.0 |

How to read it:

- **What repeats well:** the detector's means, to within 0.008, distance (2 per cent) and
  time standing. A single map repeats less well: movement on de_dust2 scored 0.679 in run A
  and 0.694 in run B, 0.015 ± 0.009 more. Seconds stuck repeat to about a tenth, plants
  to a sixth.
- **What only shows large changes:** defusals, rounds out of time, spins, hostages and
  rounds won. Two sets of the same bots can differ by 30 per cent or more in the first
  four, and by 7 points in rounds won.
- **By chance:** the first shot changed by more than its spread between A and B, though
  the bots were the same. Before believing such a row, play more games.
- **Server CPU** is from run A only, because other work ran on the machine during run B
  and made it 12 per cent dearer. It depends on the machine and its load, so the table's
  verdict on it counts for nothing by itself: to judge a change, let the old and the new
  build play alternately on an otherwise idle machine.

What the two fixes changed together; they were not measured apart:

- No row got worse.
- Spins fell from 2.66 to 1.01 a bot-hour. Run B had 2.36, so this is more than chance.
- The first shot comes sooner, after 0.245 s rather than 0.284 with lost ones counted, and the
  crosshair is on the enemy after 0.331 s rather than 0.367. Run B lies in between, and against
  it these gains are no larger than the spread.
- The mean speed fell by 1.7 per cent, yet bots cover about 2.6 per cent more ground. In runs
  A and B they covered 0.956 of the ground their speed said, and now 0.998.

#### The four levels

The [built-in lines](#skill) of the levels, played by bbots on the baseline's server folder.
Neighbouring levels played [against each other](#two-levels-against-each-other), four games of
20 minutes a side on each map, 32 games a pair. The lower level is to get 35 to 45 per cent of
the kills over all maps:

| Pair | Lower level's kills | as terrorists | as CTs | de_dust2 | de_inferno | de_nuke | de_train |
|---|---|---|---|---|---|---|---|
| Easy against Normal | 39.6 ± 2.3 % | 36.3 ± 3.3 % | 43.1 ± 3.2 % | 38.4 ± 4.8 % | 38.5 ± 5.4 % | 38.5 ± 3.1 % | 43.4 ± 4.2 % |
| Normal against Hard | 41.8 ± 2.0 % | 39.2 ± 3.0 % | 44.4 ± 2.6 % | 44.6 ± 4.6 % | 39.8 ± 3.4 % | 40.7 ± 4.5 % | 41.7 ± 3.3 % |
| Hard against Expert | 39.6 ± 2.1 % | 37.8 ± 3.2 % | 41.3 ± 2.9 % | 39.5 ± 2.5 % | 43.3 ± 3.5 % | 41.3 ± 3.7 % | 33.7 ± 6.6 % |

These are the games of the first bbot. With [the one that comes with the game](#what-bbot-is-made-of) one game a side
on each map, 8 a pair, gave the lower level 37.1 per cent of the kills for Easy against Normal, 40.0 for Normal against
Hard and 39.7 for Hard against Expert, each to within about 4.5. So the levels still stand in the same order, about as
far apart. While looks steer the view, `preaim` does nothing, and the levels differ by `reaction` and `settle`.

A single map has too few games to be judged. The games of the table are in `final/easy-normal-t` and `-ct`,
`final/normal-hard-t` and `-ct`, and `final/hard-expert-t` and `-ct` in
`~/BotBrainData/measure`.

Each level alone, with the same level on both teams: seven games on each of the four bomb maps,
in `final/easy`, `final/normal`, `final/hard` and `final/expert`. Expert played 20 more on
cs_italy, which these rows leave out:

| Row | Easy | Normal | Hard | Expert |
|---|---|---|---|---|
| Told by movement | 0.691 ± 0.004 | 0.698 ± 0.006 | 0.695 ± 0.008 | 0.688 ± 0.008 |
| Told by everything | 0.817 ± 0.006 | 0.815 ± 0.006 | 0.814 ± 0.006 | 0.828 ± 0.007 |
| Time standing | 23.0 ± 0.4 % | 23.0 ± 0.5 % | 22.6 ± 0.5 % | 22.3 ± 0.5 % |
| Units walked a living minute | 7669 ± 56 | 7608 ± 87 | 7723 ± 93 | 7762 ± 73 |
| Spins a bot-hour | 1.03 ± 0.22 | 1.07 ± 0.29 | 1.69 ± 0.35 | 1.13 ± 0.46 |
| Seconds stuck a bot-minute | 3.55 ± 0.24 | 3.60 ± 0.22 | 3.61 ± 0.23 | 3.25 ± 0.18 |
| First shot, lost ones too, s | 0.582 ± 0.009 | 0.446 ± 0.013 | 0.334 ± 0.009 | 0.244 ± 0.014 |
| First sight to within 2 deg, s | 0.706 ± 0.015 | 0.551 ± 0.016 | 0.427 ± 0.015 | 0.319 ± 0.015 |
| Turn onto an enemy, deg/s | 20.2 ± 1.0 | 28.7 ± 1.7 | 38.1 ± 2.5 | 47.4 ± 3.4 |

Each easier level reacts later, and none is told from people more easily than Expert by more than
0.01. Two rows are worth knowing. Hard spins the most, mainly on de_nuke, though not in the games
against Normal and Expert, where it made 0.79 a bot-hour and Expert 0.85. And all three levels
are stuck for about a tenth longer than Expert. The causes are the same in the same shares, only
more frequent.

Expert plays like the baseline: over all 48 games no mean changed by more than its spread.
Hostage touches vary too much to tell.

### What a bot sees

A player sees a point when no flash has blinded it, the map leaves the line to
it free, and no smoke blocks that line. This one rule (`SightLine` and `Blinded`
in [`features.h`](../src/botbrain/features.h)) decides what the policy is told of
players and threat places, which enemies a team calls out, who sees a dropped
bomb, what a lookout checks and what teammates cover, and when a bot fires.

- **Smoke.** At the first command of each server frame the adapter's
  [`bot_brain_senses.cpp`](../src/cstrike/regamedll/bot_brain_senses.cpp) tells the
  world where smoke hides players (`bb_world_set_smoke`): spheres of 115 units
  around the smoke grenades that have burst, as long as ZBot counts them, and at most
  the newest 32. A line is blocked once more than 0.7 of a radius (80.5 units) of it
  lies in smoke, over all clouds together, so two players in one cloud see each
  other at arm's length. This is how ZBot measures it;
  [`smoke.cpp`](../src/botbrain/smoke.cpp) does so without the game.
- **Flashes.** `BB_PLAYER_BLIND` marks a player for as long as the game
  counts it as blind, people too: a blinded teammate calls nothing out and covers
  nothing.

An enemy lost to either is remembered like one that stepped behind a wall, so the
policy needs no new input. A bot fires for up to half a second more at where it was,
and not for longer, as it would through a wall. What does not need eyes stays: the
map, where teammates are, gunfire it hears and what others call out.
Other parts of the map's geometry (grenade flights, corners an enemy may come
round) ignore smoke.

`bot_brain_senses 0` has learned bots see through smoke and flashes again, at once.
In 14 games of 20 minutes on de_dust2 and de_nuke bots then shot 545 times at an enemy
that smoke or a flash had hidden for a while (`late` in the log's `senses` line), against once in
as many games with it on.

### Weapons

Learned bots buy only weapons that the policy learned to fight with
([`bot_brain_weapons.cpp`](../src/cstrike/regamedll/bot_brain_weapons.cpp)).
ZBot's stock profiles hardly name any, so it draws from the whole menu, and
46 per cent of the kills in earlier games of learned bots were with weapons that
the players of the recordings hardly used. Counted over 27,942 lives as a
terrorist and 30,478 as a counter-terrorist, each of 10 s or more, their first
primary weapon and the share of all time with a gun in hand were:

| Weapon | Time with a gun in hand | First primary, T | First primary, CT |
| --- | --- | --- | --- |
| AK-47 | 30.2 % | 61.9 % | 6.0 %, picked up |
| M4A1 | 27.7 % | 5.1 %, picked up | 53.7 % |
| AWP | 12.0 % | 9.7 % | 15.0 % |
| FAMAS | 2.0 % | 0.4 %, picked up | 4.4 % |
| Galil | 0.94 % | 2.2 % | 0.3 %, picked up |
| MP5 | 0.87 % | 1.0 % | 1.2 % |
| every other primary | 0.28 % or less each | 0.2 % or less each | 0.5 % or less each |
| USP, Glock, Desert Eagle | 13.0, 7.0, 5.7 % | | |
| every other pistol | 0.01 % or less each | | |

A primary counts as learned when it was the first in at least 1.5 per cent of
the lives of a team that can buy it: the AK-47, M4A1, AWP, Galil and FAMAS. Of
the pistols the USP, Glock and Desert Eagle do. The shield does not, as the policy
cannot tell that it holds one. A learned bot

- buys the first primary of its profile that its team can buy, if that is a learned
  one it can pay, and otherwise draws among the learned ones it can pay as often as
  players had them: with money for all, a terrorist gets the AK-47 84 times in 100,
  the AWP 13 and the Galil 3, a counter-terrorist the M4A1 73 times, the AWP 21 and
  the FAMAS 6. What a plugin refuses it does not try again before the others;
- buys no primary when it can pay none of them, but armour and perhaps a pistol,
  and keeps the rest;
- keeps an AK-47, M4A1 or AWP, whichever team's it is, and replaces any other
  primary, bought or found, once it can pay one of those, but not one it has just
  bought;
- buys the Desert Eagle whenever ZBot has it buy a pistol, and never a shield;
- without a primary takes whatever lies on the ground, as people do. One it holds it
  swaps only for an AK-47, M4A1 or AWP, and only if it would also replace it when
  buying, 2.5 s after it last saw an enemy.

`bot_allow_rifles 0` and `bot_allow_snipers 0` narrow this further.
`bot_brain_any_weapon` (default `0`) set to `1` gives learned bots ZBot's choice
back, which all `bot_allow_*` settings then narrow: for a server that allows
only shotguns, say, where learned bots otherwise have pistols, or for a model
trained with other weapons. It and, while ZBot plays, `bot_brain` act at once, on what a bot buys
next; weapons in hand stay. Where the policy cannot run, for want of a model for
the bot's team or of map data, and for ZBot's own bots nothing is limited.

`cstrike/botbrain/BotProfile.db` is optional. It only gives bots names of their own
and favourite weapons: most prefer their team's rifle, some the AWP. Select
it with a `cstrike/BotPackList.db` that lists only this file:

```
"botbrain/BotProfile.db"
```

ZBot reads the profiles named there whenever a map starts, in place of
`bot_profile_db`. That setting cannot select the file on a dedicated server:
ReGameDLL registers bot settings only after `game_init.cfg` has run, so neither
that file nor the command line can set them before the first map.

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

No command of the tool writes over a file it reads, however the two paths are
spelled: it stops with a message before anything is written.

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
`DecisionSeconds` (1/32 s) and holds its decision in between, but for the glide of
its [turns](#learned-policy).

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
sent. An enemy is visible when a sight line reaches its head, chest or knees
that neither the map nor, for a live bot, [smoke](#what-a-bot-sees) blocks, and
no flash has blinded the bot,
and in view when it is also within 50° horizontally and 40° vertically of the
view direction. Enemies last seen in view are remembered where they were seen
for 5 seconds, and dead players are forgotten. A bot also remembers enemies
its team [calls out](#coordinator), at the middle of the navigation area
named and half a second old, unless it saw them itself since. No recording
shows such an enemy, since demos carry no callouts: it stands still and upright,
and when the bot has not seen it before, its weapon is not known (`weapon0`), which
[models have to be kept from acting on](#unknown-weapons). Velocities of others are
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

An **action** is a yaw and pitch rate (degrees per second) for the time until the next
decision, the forward and side keys (back, none, forward), walk, and six
buttons (attack, attack2, jump, duck, reload, use). For training, rates are
classified into 37 bins whose edges grow from 2 to 2400 °/s; `CommandFor`
turns an action back into a command with the move values a bot sends.

Any change to what the observer computes or to the action encoding must raise
`FeatureVersion`.

### Presence

Threats tell where enemies are first seen, not whether one is there at a given time.
A presence file tells how often a living enemy was within 1000 units of each navigation
area in each 5 s of the round, from recordings that show every player:

```sh
build/demo2snap/demo2snap --presence maps/ maps/de_dust2.bbpresence hltv/*.bbsnap
```

Players' own recordings and those of other map versions are skipped, and at least 20 are
needed. A round counts from the end of its freeze time until one team is out. The server
reads the file from `maps/`.

A presence file ("BBPRESEN", version 1) is little-endian: a 64-byte header with the magic
(0), the version (8), the map CRC (12), the number of navigation areas (16), the bins per
area (20, 21 of them) and the number of recordings (24), as u32, then one cell per area for
terrorists and then for counter-terrorists. A cell has a byte per bin, the share times 255; the
last bin holds everything from 100 s on. Files of another CRC, area count or size are
refused.

### Stops

People stop where few enemies would see them. The policy stops everywhere alike, and its bots stood
too often and too long in the open. With `bot_brain_stops 1` a bot of a version 1 model that knows of no enemy
stops at people's places, and as often in all as before.

A file of open places, `maps/<map>.bbopen`, tells how open each place is. For either team it takes 300
places of enemies under way (faster than 100 units a second, 8 to 100 s into a round, alike many from every
recording) and counts from how many of them there is a clear line to the eyes of a man who stands at the
place. The least open places, at which people do 40 % of their walking, are covered, the 20 % most open ones are
open, and the rest is between. The file has cells of 100 × 100 units and 90 in height, by a player's feet.

`botbrain/stops.bbstops`, one for every map, has 12 factors: for beginning to stand and for going
on, from 10 to 30 s into a round and later, under cover, between and in the open. The first
scales the odds of letting go of the last movement key, the second those of pressing one again. They apply only to
the bot's own keys, and not:

- in the first 10 s of a round, or when its age is not known;
- while the bot knows of an enemy, which it does for 5 s after it saw or heard one or was told of it, and no
  longer once that one is dead;
- on a ladder, with a grenade in hand, or after a decision whose movement keys the server replaced, as
  where the route leads, or while it plants or defuses;
- where nobody was in the recordings.

With factors of 1 or `bot_brain_stops 0` a bot sends the same commands as before, to the last bit.

[`tools/botbrain_stops.py`](../tools/botbrain_stops.py) makes both files, from recordings of HLTV or
spectators and from play records:

```sh
python3 tools/botbrain_stops.py open --maps maps/ --output maps/ hltv/*.bbsnap
python3 tools/botbrain_stops.py count --maps maps/ --output people.json hltv/*.bbsnap
python3 tools/botbrain_stops.py count --maps maps/ --output before.json before/*.bbplay
python3 tools/botbrain_stops.py factors people.json before.json stops.bbstops
```

`count` counts stands: slower than 20 units a second for at least 1 s, with no enemy in a clear line in the last
3 s or the next one. `factors` takes people's rates of beginning and leaving, scaled so that the bots
would begin and leave as many stands as they did, and divides them by the bots' own. A key
let go of is no stand yet, so play with the file, count again, and correct it:

```sh
python3 tools/botbrain_stops.py factors people.json before.json next.bbstops --played after.json --from stops.bbstops
```

The shipped files come from 61 to 69 HLTV recordings a map and three rounds of simulated games on de_dust2,
de_inferno and de_nuke. In 54 other simulated games of 6 minutes, against the same games without them:

| | Without | With | People |
| --- | --- | --- | --- |
| 20 s stretches with 2 s or more of standing in the open | 16.3 % | 11.6 % (−4.6 ± 1.8) | 5.1 % |
| Of the time standing, in the open | 35.0 % | 22.9 % (−11.7 ± 3.7) | 4.0 % |
| Standing, of the time with no enemy about | 16.5 % | 16.7 % (+0.1 ± 1.1) | 37.7 % |
| Mean length of a stand | 2.7 s | 2.7 s | 5.7 s |

The first two rows go by enemy places from other recordings than those of the files. Hits, kills, planted bombs and
bots in each other's way did not change.

In 36 games of 20 minutes on a server with them and 36 without, on the same maps:

| | Without | With | Professionals |
| --- | --- | --- | --- |
| 20 s stretches with 2 s or more of standing in the open | 15.6 ± 1.1 % | 9.9 ± 0.9 % | 5.1 % |
| Of the time standing, in the open | 31.8 ± 2.3 % | 19.2 ± 2.2 % | 4.0 % |
| Standing, of the time with no enemy about | 14.2 ± 0.6 % | 15.4 ± 0.9 % | 37.7 % |
| 20 s stretches with 2 s or more of standing in cover, facing something within 150 units | 9.2 % | 13.7 % (+4.4 ± 2.0) | 7.3 % |

Kills, hits, planted bombs and bots in each other's way did not change by more than the error. But, as the last row
shows, most of the stands they no longer make in the open they make in front of a wall. [Looks past
walls](#walls-next-to-a-bot) came after these games.

Bots still stand half as long at a time as people. The factors hold for 38 % of their quiet standing from 10 to
30 s into a round and 56 % of it later, since bots often still know of an enemy they heard or were told of, and a
third of their stands ends when the server frees a bot that gets nowhere.

Both files are little-endian. Files of another version, size or map, or with a factor below 0.25 or above 4, are
refused, the console says so, and bots stop as they learned.

| File | Bytes | Layout |
| --- | --- | --- |
| `.bbopen` | 64 | The magic "BBOPENPL" (0), then u32: version (8: 1), map CRC (12), places of enemies (16: 300), units a cell (20: 100) and in height (24: 90); i32[3] the grid's first cell (28), u32[3] its cells each way (40), at most 1024; u32: the most places that see a covered cell (52) and one between (56), recordings (60) |
| | 1 a cell | For terrorists and then for counter-terrorists, x first, then y and z: how many of the 300 places see the cell, the mean over up to 6 spots in it; 255 where nobody was |
| `.bbstops` | 32 | The magic "BBSTOPS\0" (0), then u32: version (8: 1), ages of the round (12: 2), classes (16: 3) |
| | 48 | f32 factors: of beginning, then of going on; for each the earlier age first, and in it covered, between, open |

### Keeping to the way

Bots walk back to where they have just been more often than people: they get 150 units away and are back within 64
units inside 12 s, with no enemy in sight, 2.3 times a minute, people 1.6 times. The coordinator does not know
where a bot is going when it sends it somewhere, and the bot follows its way only half the time: for 28 % of its own
walking it goes against it, and half of the turns back come right after that.

`bot_brain_way` changes both. With `1` the coordinator weighs [where its bots went](#where-its-bots-went) as
long as the team knows of no enemy. With `2` a bot of a version 1 model keeps to its way as well. The host says
in which direction the way goes on, `way_yaw` of the [intent](#intent) with `BB_INTENT_WAY`, which is the
`path_yaw` of the bot's [route](#generated-navigation). The odds of each pair of movement keys that leads within
45 degrees of it are multiplied by 2.5, those of each pair that leads more than 90 degrees off it are divided by
as much, and those of running across and of standing stay. The view and the buttons are drawn as ever. It does
so only on the run, at 100 units a second or more, and not:

- while the bot knows of an enemy;
- on a ladder, with a grenade in hand, or after a decision whose movement keys the server replaced;
- with a living teammate within 200 units ahead, up to 60 degrees to either side of the way;
- for 3 s after something held it up: it pressed movement keys for a quarter of a second at less than 40 units a second.

With `0`, or where the host tells of no way, a bot sends the same commands as before, to the last bit.

In 54 simulated games of 6 minutes on de_dust2, de_inferno and de_nuke with `2`, against the same games with `0`:

| | `0` | `2` | People |
| --- | --- | --- | --- |
| There and back, a minute with no enemy in sight for 3 s | 2.26 | 1.99 (−0.27 ± 0.12) | 1.6 |
| Straight distance of the way walked in 10 s, median | 57.0 % | 61.5 % (+4.5 ± 1.6) | 66 % |
| Own walking against the way | 26.7 % | 17.9 % (−8.8 ± 0.8) | |
| From a call to the bomb or a site until 200 units nearer | 4.2 s | 3.7 s (−0.5 ± 0.4) | |
| Slowed with a teammate within 60 units, of life | 0.98 % | 0.70 % (−0.28 ± 0.16) | |
| Enemies that come into sight more than 30 degrees off the crosshair | 14.4 % | 16.3 % (+1.9 ± 2.8) | 12 to 13 % |

Being stuck, kills, planted bombs, the time to turn to a new enemy and where bots stand did not get worse by more than
the error. Bots that kept to their way with a teammate 100 to 200 units ahead ran into him more often.

In 18 games of 20 minutes on a server with `2` and 18 with `0`, on the same maps, bots went there and back 2.12 ± 0.09
times a minute instead of 2.36 ± 0.12, and the straight distance rose from 57.1 to 59.8 % (+2.7 ± 2.0). Nothing got
worse by more than the error, but that is a third of the way to people where half was asked for. So the setting is `0`.

### Places

Where to look depends on the place, and walls alone do not tell it. A table of places holds what
people did at each place of a map: where they looked, and where enemies came into their sight. A
[model that draws turns](#models-that-draw-turns) can ask to be told of it, in 30 numbers around its
crosshair:

- 1 where the table knows the place, 0.5 where its shape stands in for a table, and 0, like all the
  other numbers, where nobody of the recordings was;
- how much people look into each of 13 sectors around the crosshair, with edges at 5, 15, 30, 50, 80,
  120 and 180° on both sides: 0.5 × ln(share / share of the circle + 0.1);
- the same for the directions from which enemies come into sight;
- twice the share of each of the two within 30° of the crosshair;
- twice the share of the looks that goes where people look less than at the crosshair.

A table has cells of 100 × 100 units on the ground and 90 in height, by the top of a standing player's head:
36 units above a player's origin, also when it crouches.
Each cell has for either team ten rows: the looks of those who stand, those of players who run each of
eight ways of the world, and the sights. A row is a circle of 36 directions of 10°, anticlockwise from
yaw 0, whose shares add up to 1. The bot is told what lies between the middles of the four cells around
it, between the two ways nearest its own, and between standing (up to 40 units a second) and running
(from 100). Everything it needs for that is in the features, so recordings and play are read alike.

On other maps two small networks in the model file stand in for the table, one for the looks and one
for the sights. They give a score to each of the 16 directions around the bot in which the features
measure walls, from how far it sees there and beside it, its own way, the route's next steps and the
goal. The same 30 numbers are then made of the shares.

[`tools/botbrain_places.py`](../tools/botbrain_places.py) makes the files from the trainers' table of all
their maps, which holds no checksums: the folder must have the very maps that the recordings were
made on. It refuses a map whose world has another size.

```sh
python3 tools/botbrain_places.py places.bin --maps maps/ --output maps/
```

The server and a [replay](#replaying-a-recording) read `maps/<map>.bbplaces`. A file for another version of
the map is refused, the console says so, and the bots go by the shape of places. The file is
little-endian ("BBPLACES", version 2; version 1 is the trainers' own):

| Record | Bytes | Layout |
| --- | --- | --- |
| Header | 64 | The magic (0), then u32: version (8), map CRC (12), number of cells (16), rows a cell (20: 20), directions (24: 36), units a cell (28: 100) and in height (32: 90); i32[3] the grid's first cell (36), u32[3] its cells each way (48), at most 1024; 0 (60) |
| Cells | 4 each | u32 where in the grid the cell lies, x first, then y and z, rising |
| Rows | 720 a cell | For terrorists and then for counter-terrorists the looks standing, the looks running at 0°, 45° and so on, and the sights; a byte for each direction |

Files of the wrong size, with cells out of order or outside the grid, or with an empty row are refused, and
so are those whose grid reaches more than two cells past the map's box on any side. The box is reckoned from
its middle and half size, as features are, in the library and in the tool alike.
A byte is the root of a share, 255 for the largest of its row, and the reader makes the rows add up to 1
again. On 1,600 rows from recordings of the four maps this moved the 30 numbers by 0.0007 on average and by
0.06 at most; bytes that hold the shares themselves would move them by 0.0026. The chance of a yaw bin, as
three networks gave it, moved by 0.0001 in all on average and by 0.0023 at most. The files made for
de_dust2, de_inferno, de_nuke and de_train have 0.9 to 1.9 MB. None comes with the game, as the
shipped model is not told of places.

### People's grenade places

```sh
build/demo2snap/demo2snap --places maps/ maps/de_dust2.bbnadeplaces one.bbsnap one.bbnades \
    two.bbsnap two.bbnades --public three.bbsnap three.bbnades
```

gathers people's throws from pairs of a recording's snapshot file and its `.bbnades` file
([grenades](#grenades)): those whose throw and burst are known, with the round's clock read
from the snapshots. Where the server's clock started anew within a demo, a throw goes by
the rounds of its own part, and one at a time that both parts have is left out. It needs
100 throws. Most recordings are professionals', so each throw from a public server weighs
as many times more as there are more throws of professionals, at most 12 times: a mix of
half and half where there is one public throw to twelve.

A file ("BBNPLACE", version 1) is little-endian: a 64-byte header with the magic (0), the
version (8), the map CRC (12), the number of throws (16) and of recordings (20), as u32,
then 20 bytes a throw: i16[3] thrower's origin, i16[3] burst, i16 pitch and yaw in
hundredths of a degree, u8 seconds into the round, u8 flags (bits 0 and 1 the kind: 0
explosive, 1 flash, 2 smoke; 4 a counter-terrorist's, 8 bomb planted, 16 on a public
server), and u16 the number of its recording. Bursts within 300 units of each other are one
place; it takes three throws from two recordings to count.

### Grenade log

With `bot_brain_grenade_log 1` the server log tells of learned bots' grenades. Every line
starts with `bot_brain: grenade`; `<plan>` is `hidden` (at an enemy in cover), `smoke`,
`entry` (ahead) or `people` (a place of people's), times are seconds into the round, and -1
stands for no living enemy:

- `burst <map> <plan> <kind> <T|CT> at <time> from <x y z> to <x y z> enemy <units> least
  <units> later <units> mates <n> self <0|1>`: the nearest living enemy's distance as it went
  off, the least within the next 6 s and the one after 6 s; for a flash, the teammates it went
  off in sight of, within 1500 units and 60° of their view, and whether the thrower was one;
- `landed <map> <plan> <kind> <T|CT> at <time> speed <units/s> off-plan <units> off-place
  <units>`: with each burst, how fast the thrower was as it let go, and how far the grenade
  went off from where it was aimed and from the place the throw was for;
- `given-up <map> <plan> <kind> <T|CT> at <time> after <seconds> pin <0|1> reason <reason>`:
  a throw begun and not made: `blocked` (no flight from where it was by then), `enemy`,
  `too-long`, `ladder`, `bomb`, `died` or `round-over`;
- `refused <map> <plan> <T|CT> at <time> reason <reason>`: a plan not made, the first of its
  sort in a life: `none-carried`, `bomb-carrier`, `done` (once a round), `quiet` (enemy seen in
  the last 5 s), `contested` (nobody to smoke for), `rate`, `place` (nothing known here),
  `distance`, `sight`, `shared` (a teammate's), `reach` (no enemy can be there yet), `presence`,
  `no-flight` or, with `bot_brain_grenade_lead 1`, `narrow` (a throw from where the bot will
  be, but not from places near that);
- `life <map> <T|CT> lived <seconds> money <n> bought <n n n> carried <n n n> threw <n n n>
  asked <n> refused <plan>/<reason>:<n>,...`: a whole life, explosives, flashes and smokes in
  that order, the money before buying, and how often each reason stood in the way.

`tools/botbrain_grenades.py --log server.log` turns logs into the measures of the next
section and a table of the reasons.

### Grenades

`demo2snap --grenades` writes what a demo tells of grenades to a file of its own, so
that snapshots and training samples stay as they are:

```sh
build/demo2snap/demo2snap --grenades match.dem match.bbnades
```

| What | Source |
| --- | --- |
| Carried | `AmmoX` of the ammunition `WeaponList` names for the three grenades, for the recorder only; nothing from the moment it dies. HLTV shows no one's. |
| Throw | The grenade's entity appears within 150 units of its owner; the owner's place, velocity and view are the throw's. The radio call "Fire in the hole!" (`SendAudio`) reaches the thrower's team, also for throws out of sight. |
| Kind | The entity's model, or the sound or explosion it ends with; for a throw of the recorder's own known only from its call, the one carried count that falls within 0.25 s. |
| Burst | The sounds `flashbang-` and `sg_explode`, and for an explosive the first of its two explosion sprites (scale 25; the bomb's are larger), matched with the grenade nearest to it. |

A burst that was not heard is where an explosive or a flash was last seen as its fuse ran
out. A throw that was not seen has the time of its call, or of its burst less the fuse of
1.5 s (1.6 s from the message that first shows the grenade), and its place is where the
grenade was first met. A throw known only from its call has no place: 84 of the 2241
own throws from public servers below, nearly all in 5 recordings.

How complete that is, over 537 recordings of de_dust2, de_inferno, de_nuke and de_train:

| | Players' own, professionals | Players' own, public servers | HLTV, professionals |
| --- | --- | --- | --- |
| Recordings | 240 | 137 | 160 |
| Recorder's throws, or all of HLTV's | 6231 | 2241 | 25850 |
| of them seen leaving the hand | 98 % | 95 % | 98 % |
| of them with a burst | 97 % | 94 % | 99 % |
| Teammates' throws called | 30055 | | |
| of them with a burst | 77 % | | |

A recorder who lost a grenade without a throw had nearly always just died: 169 of 174
times in 120 of the players' own recordings. The enemy's throws show in a player's own
recording only where he saw or heard them.

`tools/botbrain_grenades.py` measures the throws of HLTV's recordings: throws in a minute
lived, the shares of the kinds, and the share of explosives and flashes that were wasted,
with no living enemy within 1000 units of the burst either as they went off or 6 s
later:

```sh
python3 tools/botbrain_grenades.py match.bbsnap    # with match.bbnades beside it
python3 tools/botbrain_grenades.py --log server.log # learned bots, with bot_brain_grenade_log 1
```

| | Recordings | Throws a minute | Explosive / flash / smoke | Wasted |
| --- | --- | --- | --- | --- |
| Professionals, HLTV | 32 | 1.07 ± 0.07 | 35 / 53 / 12 % | 0.13 ± 0.02 |
| of them on de_dust2 | 8 | 0.96 ± 0.05 | 38 / 52 / 10 % | 0.21 ± 0.02 |
| A public server, HLTV, de_dust2 | 31 | 0.75 ± 0.03 | 45 / 44 / 12 % | 0.19 ± 0.01 |

The learned bots' rollouts hold no grenades: only a server's [log](#grenade-log) tells of theirs.

A grenade file ("BBNADES", version 1) is little-endian: a 104-byte header, then the
throws in order of time, then what the recorder carried. A file of another version or
size is refused.

| Header offset | Type | Field |
| --- | --- | --- |
| 0 | char[8] | `BBNADES\0` |
| 8 | u32 | Version, 1 |
| 12 | u32 | Header bytes, 104 |
| 16 | char[64] | Map name |
| 80 | i32 | Network protocol |
| 84 | i32 | Recorder's entity, 0 for HLTV and spectators |
| 88 | u32 | Map CRC |
| 92 | u32 | Number of throws |
| 96 | u32 | Number of carry records |
| 100 | u32 | 0 |

A throw has 80 bytes: f32 server times of the throw and the burst (0 when unknown); i32
weapon id, thrower's entity and team (0 when unknown); u32 flags (1 seen leaving the hand,
2 burst known, 4 burst taken from where it was last seen, 8 called, 16 the recorder's,
32 bomb planted); f32 time remaining on the round's clock; u32 entity of the grenade;
f32[3] thrower's origin, velocity and view angles, and the burst. A carry record has
16 bytes: the f32 server time from which it holds, and i32 numbers of explosives, flashes
and smokes.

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
| Detector, de_dust2 | 0.871 (7 games) and 0.826 (1) | 0.879 (5) | 0.878 (5) |
| Detector, de_nuke | 0.877 (7) and 0.881 (7) | 0.872 (7) | 0.878 (6) |

The detector tells bots from people by what a spectator sees, and lower is more like
people. The numbers are the mean AUC of games of 20 minutes, each scored by itself with
samples 0.043 s apart, so they are not comparable with the AUCs elsewhere in this
document. Each set was of seven games; those in which bots decided fewer than 30 times a
second instead of 32, because the machine was busy, are left out: most of the second set
without on de_dust2. Each set had to stay within 0.01 of the worse set without, which on
de_dust2 left little room: ways do not make bots look more like people. In all 14 games
with ways 870 of 896 landed. In a match on both maps the bots with all three won 92 of
163 rounds, 56%, against bots with none, so they do not play worse. All of these games
were played with every weapon allowed and with bots that see through smoke. With only
[learned weapons](#weapons) seven games score 0.842 on de_dust2 and 0.848 on de_nuke, and
with [smoke and flashes](#what-a-bot-sees) hiding enemies as well 0.829 and 0.851.

On de_nuke most of them were one way. In a run of de_dust2 with
`bot_brain_nav_ways 0`, 13 rounds, 69 of 73 jumps and gaps landed. On de_train bots
come by a way about once a round, too seldom for a test of this length. The
last column but one is from recordings, not from a demo of these runs.

### Coordinator

Players do not move alone: they call out what they see, take sites together
and split up to cover them. A **coordinator** is what a team knows together
and where it sends each of its players. Its memory, `TeamMemory` in
[`team.h`](../src/botbrain/team.h), keeps for one team where its players
last saw each enemy still alive (in their line of sight, with neither smoke
nor a flash hiding it, and within 60° of where they looked), where players of both teams died this round and the
site the bomb went down on (the objective nearest a live terrorist then).
Apart from that, for its bots and not its model, it notes where its players
heard enemies fire: within 1250 units of one of them, where gunfire falls
silent in Half-Life, and not with a knife or a silenced weapon
(`BB_PLAYER_FIRING`, a shot within the last quarter second). A bot thinking
with its team's coordinator in its snapshot (`bb_snapshot.team`) hears the
newer of the two for each enemy as a callout: unless it sees that enemy or
saw it itself since, it remembers it at the middle of the navigation area
named, half a second old. A callout says which of the two it is, and a sighting
carries along where the enemy was heard, for bots with a [reaction](#skill): of an
enemy pending for it such a bot takes only where it was heard, and so does its
route's lookout, which turns to the middle of the area there
(`bb_route_set_pending`). Nor does the team see through such a bot before it has
noticed: the host tells the coordinator which enemies it has
(`bb_coordinator_set_noticed`), and of those the coordinator's test has it see only
these are called out. People and bots without a reaction are not told of and call out at once.
Gunfire is heard whoever noticed. Bots that knew only what they saw themselves
ignored their teammates' fights and deaths. A coordinator created without a
model only does this, and sends nobody anywhere. A
round starts when the freeze period ends or the round timer is set back by
more than 30 s, as spectators see it, and ends when a team is out.

The coordinator knows no map. Every 2 s (`TeamDecisionSeconds`) it goes
through its team's live players, the people first, and the bots after the hostages,
which count as sent to their hostage or the rescue zone, then the other bots in a random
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

#### Where its bots went

The coordinator's network knows where a player stands, not where it came from. A
[model that draws turns](#the-file) can bring 15 numbers by which the coordinator of its team weighs what its
own network says. Before a bot's destination is kept or drawn, the score of each region becomes the
network's score times the first number, plus one of the others:

| Number | For |
| --- | --- |
| 2 | another region, when the bot stood: it came less than 60 units in the last 2 s |
| 3, 4 | the region it is in, when it moved and when it stood |
| 5 to 15 | another region, by how much of the bot's way of the last 2 s led there: from all of it away, in 11 equal steps, to all of it toward |

How much of the way led there is how much shorter the walk to the region has become, as a share of how far
the bot came. A region that the bot could not walk to then or cannot now counts like one the way did not
lead to. The way starts anew with each round and life. People are weighed as before, and so is every bot
of a team whose model has no such numbers, unless `bot_brain_way` is `1` or `2`: then the coordinator goes by
numbers that the library holds (`PeoplesCoursePlan`, `bb_coordinator_plan_by_people`). They were fitted to where
the players of 219 recordings went next. On recordings of others the log loss of that fell from 1.75 to 1.59. These
count only while the team knows of no enemy: none of its players saw or heard one in the last 5 s.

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

Decisions are taken on the recorder's command clock, which runs on by 1/32 s
a decision as a live bot's does; each is the snapshot nearest to its tick. A
decision's features come from its snapshot. Its turn is the change of view from
the decision's previous command to the next decision's previous command, divided
by the time between them, so it covers exactly the commands made after the
snapshot was read.

A key goes down or up somewhere in a window; the decision nearer to that moment
tells it. The movement keys and walk are those held at the middle of the window.
A button changes when it changed at any time since the middle of the window
before, so a jump or a second shot of a single command is not lost. The moment
is taken halfway between the two commands that show the change, and a tie goes
to the earlier decision.

Until 28 December 2026 a decision was the first snapshot at least 1/32 s after
the one before, and its keys were those of the window's end. Packets mostly come
10 ms apart, so decisions lay 0.044 s apart (`library9` and older training
sets), while bots take theirs every 0.031 s. A policy that learned from
them changed keys, fired and began turns 1.3 to 1.4 times as often as people,
and keys and shots came 0.022 s before their time. Over six recordings (three
of professionals, three of public players):

| At a bot's 32 decisions a second, against the recording | Before | Now |
| --- | --- | --- |
| Decisions a second of play | 20.0 to 23.2 | 31.7 to 32.0 |
| Forward and side key changes, times too many | 1.29 to 1.58 | 0.94 to 1.00 |
| Shots begun and ended, times too many | 1.11 to 1.56 | 1.00 to 1.02 |
| Turns begun, times too many | 1.21 to 1.42 | 1.02 to 1.15 |
| Fire told before it was pressed, ms | 21 to 26 | 3 to 6 |

The last column is of five of the six. In the sixth, of a public player, packets
come 40 ms apart, and none is made up between them: it now has 25 decisions a
second, 1.3 times too many changes and keys 20 ms early.

An episode is one stretch of a life: it ends when the recorder dies, leaves
the teams, is teleported (moves faster than 2000 units/s plus 64 units, as a
round restart moves survivors), or snapshots are more than 0.25 s apart. The
first decision of an episode gets no label: after a respawn the client still
sends the view it died with until the server's new view arrives. A decision
whose window is longer than 2/32 s gets no label either: at least one decision
passed in it that no packet shows, and how its turn was made is not known. Nor
does one whose view turns faster than 5000 °/s. The next decision then has no
previous one, and the clock starts again at the first packet after a gap.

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
| Sample | 892 | f16 features, u8 yaw bin, u8 pitch bin, u8 forward, u8 side, u8 walk, u8 buttons, u16 flags (bit 0: has previous decision), f32 yaw rate, f32 pitch rate, u32 episode, f32 server time |

Known gaps between demos and the server:

- The freeze period is not detected in demos (its round time counts down the
  freeze instead). Round time runs on in demos from the last message; bots of version 1 are
  told whole seconds, up to one less, those that [draw turns](#models-that-draw-turns) the same as
  demos. Servers with
  `show_bomb_timer` send the bomb's countdown after a plant, which bots never
  see.
- The bomb counts as planted until the next round in demos, also after a
  defuse; a demo started after a plant does not know of it.
- In demos of network protocols 45 and 46 `round.bomb_planted` is almost always
  0: their `BombDrop` message has no byte that tells a plant from a dropped
  bomb. Every plant also comes as a text and a radio message, which the
  converter does not read yet. Setting the flag to 0 where the bomb was down
  raised the shipped policy's loss by 0.1 per cent.
- For what a bot sees, doors are always closed and breakables intact, also
  after one broke, and sounds are not observed but for the gunfire a team notes.
- A dead recorder who watches another player through that player's eyes is sent
  that player's state, alive. He counts as dead, by his observer mode, only in
  snapshots converted since that was added. Older ones, and so the shipped
  policy trained on them, hold the other's movement as his own play, with his
  idle keys and view: 16 per cent of the play rows in 150 held-out recordings.
  A snapshot does not keep the observer mode; convert again from the `.dem`.
  Threat maps and learned ways built from older snapshots hold it too.
- A paused match ends the episode in play records, but not in training samples,
  which keep the frozen player with his running client's keys and view.
- Some public servers send every other player as a spectator. The converter
  leaves spectators out, so recordings made there show no teammates or enemies.
- Smoke and flashes hide enemies from live bots but not in recordings, which do
  not hold them: there, a player who fires through smoke or waits out a flash
  counts as seeing what the map leaves in the open.
- Walk is a move slower than 140 units. The Steam client clips moves to the
  weapon's speed before scaling them by `cl_movespeedkey` (0.52), so its demos
  walk at 109 to 135 units (115 with an AK-47, 130 with a knife) and run at
  150 to 250. This repository's client scales first (400 × 0.52 = 208) and
  clips after, so its walking reads as running. A key pressed and released in
  the same frame (a quarter strength, 100 units) also reads as walking.
- A button is told changed at most once a decision, so more than 16 presses a
  second are told as fewer. Movement keys let go and pressed again between the
  middles of two windows are told as held.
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
within 700 units who is not blinded has a sight line to, and, for a bot running faster than 150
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
every command turns the view over the server time since the bot's
last command (the fallback command's `msec` for the first one, which is
rounded down to whole milliseconds), from the view angles in the snapshot, and
holds the keys and buttons. With an enemy in sight it turns at the decision's rates. With none
its speed goes evenly from the one the view had to those rates within `DecisionSeconds` and
then stays there (`TurnGlide`; a [hand](#the-hand) says itself how fast): a view whose speed
jumps at every decision looks rough. How far
the speed jumped from one step to the next within a turn on foot fell from 0.17 of the turn's speed to 0.16
(0.12 for one player recorded at 180 frames a second), and turns over 30° made in one sweep rose from 75 to 80
per cent (82). A bot's first decision, one after the host turned the view itself
(`bb_bot_overrule` with `BB_PART_VIEW`) and one after a pause have no speed to go from. Movement keys are sent as move values and as key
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

### Models that draw turns

A model file of version 2 ([`turn_network.h`](../src/botbrain/turn_network.h)) holds a network
that was trained to give whole turns, not only the next step of one. Its bots do what it draws:
the rules above, which shift the odds of version 1, do not apply to them, and most of the
adapter's do not either. Version 1 models play as before.

Besides the observer's features the network is told two things as bins, one input for each bin,
of which one is 1 and the others 0:

- the yaw and pitch rate bins of its last three decisions, all 0 where there were none: at the
  start of a life and after a gap or teleport;
- how far the nearest visible enemy's head is off the crosshair, to the side and in height, in
  25 bins each with edges at 0.25°, 0.5°, 1°, 1.5°, 2.5°, 4°, 6°, 10°, 16°, 30°, 60° and 120° on
  both sides, all 0 with no enemy visible.

With the 434 features those are 706 inputs. A file can ask for more, which show slow and long
turns better than three bins do:

- the log speeds of the last few decisions, up to 16, first in yaw and then in pitch;
- the sums: how far the view came in its last few decisions, in yaw and pitch, for up to 8
  numbers of decisions of at most 16. A decision counts with its rate times the seconds that the
  view turned at it: in recordings the time to the next decision, in play see
  [below](#what-really-happened).

Both are 0.5 × ln(1 + |x| / 5) with the sign of x, in degrees a second, or for a sum in twice its
degrees, and rounded to 16-bit floats, as the trainers kept them. What is not known counts as 0. The
networks with 8 speeds and the sums of 4, 8 and 16 decisions have 728 inputs. They decide every
1/32 s, like version 1.

Last, a file can ask for the 30 numbers of [places](#places), which go in as they are. With them the
networks have 758 inputs. A bot of such a model goes by the map's table if there is one, otherwise by the
shape of each place.

Three layers of 512 give the 87 logits of version 1.
The yaw bin is drawn first; a small layer that is told it then corrects the pitch logits,
since players turn both ways at once.

The bot decides as often as the file says, every 0.04 s or every 1/32 s, on a clock that runs on:
at 60 frames a second single decisions come up to a frame late, but there are 25 or 32 a second at
any frame rate from 60 to 1000. Loading refuses a model that decides less often than every 1/16 s: the
network is never told of [more than two steps](#what-really-happened) of 1/32 s since its last decision, so
it would hear a wrong time at each one. Between decisions the view turns at the rates drawn, without the glide of version 1, and
the keys stay as drawn. The choices are drawn at the odds the network gives, and the rate inside its bin as in
version 1, near the last one if that was in the same bin. So `temperature`,
`onset`, `odds_off` and `pace` change nothing, nor do [looks](#looks) and the [hand](#the-hand). Of
a [skill](#skill) only `reaction` counts. The bots write no [rollout](#rollout-file), whose
format has no place for the new inputs.

The network is not told of enemies that only its team saw or heard. Recordings hold no callouts, so
it hardly ever saw an enemy whose weapon is unknown while it learned. In the slot of the nearest
enemy that input counts ten times over, which is the most the trainers scaled any input by. In the
other four slots it counts nothing. With callouts such an enemy filled a slot in a third of the
decisions. The coordinator still sends the bots by what the team knows.

**Habits.** People differ: one turns more than another, stops more often or ducks more. A model file can
bring a table with a row of numbers for each of many people, and the features that hold them. The trainers
measured them in each recording and showed them to the network beside what its player did. At the first
decision of a life the bot draws one row and keeps it until it dies, so it plays that life in one person's
ways. The rows are drawn with the bot's own random numbers. A server numbers its bots from 1 at each start, so
by that number alone the first bots of every start would be the same people. The seed is therefore mixed
from the bot's number and one that the server takes from the clock as it starts
([`bbot_seed.h`](../src/cstrike/regamedll/bbot_seed.h)), which its [log](#looking-at-it) tells.
`bot_brain_seed` (default `0`) sets that number to any from 1 to 16777216, and then the same bots have the
same habits in their first life each time; what comes later depends on how they play. It counts for bots
that join after it is set, and only for models of version 2: the seed of the others is the bot's number, as
before. The numbers go into features that are always 0 otherwise. A model without a table draws nothing and
leaves the features as they are.

#### A teammate in the line of fire

No learned bot fires a gun through a teammate, whether its policy, its network or ZBot, which has the
trigger of a sniper rifle, pressed the key. The adapter looks along the shot, by the view of the command and
the kick of the gun, for the boxes of the living players, 8 units wider on each side. With a teammate's up to
800 units ahead and no enemy's before it the key stays up, while the bot turns and walks on. A burst that
already runs goes on for 0.2 s. The network is told that the key did not go down
(see [What really happened](#what-really-happened)). A slash with the knife is kept from a teammate
within its reach of 80 units in the same way, but never goes on; the second button of a knife and grenades
are not concerned, nor is a game where everybody is an enemy.
[`bot_brain_fire.cpp`](../src/cstrike/regamedll/bot_brain_fire.cpp) holds the test.

The numbers are from 824 recordings of professionals. With an enemy in the picture they begin to
press the trigger so many times a second:

| A teammate in the line | Presses a second |
| --- | --- |
| up to 200 units away | 0.93 ±0.18 |
| 200 to 400 | 0.98 ±0.30 |
| 400 to 800 | 1.11 ±0.38 |
| 800 to 1500 | 1.82 ±0.84 |
| none | 2.90 ±0.09 |

When the line passes a teammate's body under 200 units away by up to 4 units they press 1.43 ±0.35 times a second,
by 4 to 12 about 1.9, by 12 to 20 2.24 ±0.32. In 188 cases a teammate nearer than 200 units came into the
line of somebody who held the trigger. Half of them had let go 0.19 s later, against 30 % in 0.2 s without one,
and half of those teammates were out of the line again by then. ± is two standard errors over recordings.

ZBot's test, which only version 1 bots had, let shots through: it minds teammates only with friendly
fire on when ZBot presses the trigger itself, goes by the view of the command before, and by a line without
width against the parts of the body instead of its box.

In six games of 20 minutes each, two on de_dust2, de_inferno and de_nuke, presses with a teammate under
200 units away in the line:

| An hour of life | Without the check | With it | People |
| --- | --- | --- | --- |
| a version 1 bot | 5.6 ±1.9 (18 games) | 0.2 ±0.2 | 2.1 |
| a bot that draws its turns | 13.6 ±4.9 (6 games) | 0.1 ±0.1 | 2.1 |

A version 1 bot was held back 30 ±16 times an hour, half of them with an enemy in sight, one that draws
its turns 65 ±12 times. Kills an hour went from 64 by -1.6 ±4.7 and from 46 by -2.1 ±4.6, compared map by
map. The games without the check of the second kind ran on an older build.

#### What really happened

The game does not always run what the network drew. The planner has the view and the trigger
during a throw, the route on a ladder and in a jump, ZBot while it plants or defuses, and the
runs to the bomb or a hostage have the keys. A recording holds what a player did, whoever
decided it, so the network must be told the same. After every command the server calls
`bb_bot_ran` with what it ran. At the next decision the network is then told

- the movement keys, walk, attack, jump and the rest that were really held, by the rules of the
  [training samples](#training-samples): keys at the middle of the decision, buttons at any time in it;
- the turn that the view really made, as a rate and as its bin, if another view than the bot's
  own was run. Otherwise the rates and bins it drew stay, to the last digit. Only a pitch that
  ends at 89°, the steepest there is, is told as the view went, for it may have been drawn to go on.

If the server gave the bot a moment it cannot use, the game ran ZBot's command, and the network is
told of that one, at its own time. The bot then turns on from there.

A view that the game sets, rather than turns, is no turn: the difference between the view that was run
last and the one that the next snapshot shows is left out. Before this it was left out only as long as
no other command was run in the same decision, or the jump was told as a turn.

Walk without a movement key counts as none, as in recordings, also when the network drew it so.
In half an hour of games on three maps 3.5% of the decisions had other movement keys, buttons or
turns than were drawn, 1.6% another turn. Of the 3.5% the route's moves and the grenade throws made
a quarter each, the runs to the bomb and hostages as much, and planting and defusing an eighth;
several can fall in one decision.

A server that is late breaks nothing off. The export leaves out windows of more than two
decisions, since one may be missing there; a bot held its decision all that time and knows
what it did. Before this 1.5 to 2.4% of the decisions in games at four times the speed were told of
no past at all.

But a late frame shifts the turns. It asks for a decision, and the rates drawn then, not those drawn
before, turn the view over the time that has already gone. So in the sums a decision counts with the
time that its own rates turned the view. On even frames, to 1 ms, that is the time between the two
decisions, as in recordings. Before this it was always the time between them. After one frame of 0.1 s
three networks were told that the view had just come 2.5 to 3.5° where it had come 0.5 to 0.7°, and
at the next decision of less than a third of the way it had come since.

Nor is the network told of more than two steps of 1/32 s since its last decision, however late the
frame. The export gives no label to a longer window, so recordings hardly hold one: 0.13% of the
professionals' training rows are above two steps and 0.45% of the public players', where the server's
clock was off the player's. The feature itself ends at four. On recordings the three networks turned a
quarter to a third slower when told of four steps than of one, and 5 to 7% slower at two, so a bot went
still just after a hitch.

The timer runs on for these bots, as it does in recordings. Bots of version 1 are told whole
seconds, as before.

What the adapter still does, since the network knows nothing of it or the game needs it:

- buying, and which weapon is in the hand;
- ZBot runs the bot while it plants, defuses or runs from the bomb;
- the goals of the [coordinator](#coordinator), and the route's own moves: jumps, ladders, lifts and
  what must be broken. After a ladder the view comes level again;
- the runs to the bomb, to hostages and into the rescue zone, and waiting to retake, with the
  keys only; the view stays the network's;
- [grenades](#grenades): the planner picks the throw and has the view and the trigger while it
  throws, and only then, because no grenade leaves the hand otherwise;
- no shot [through a teammate](#a-teammate-in-the-line-of-fire);
- no shot or stab where a hostage is in the way, and no step over the edge of a pit on hostage maps.

Left out are the run through quiet places, the step around teammates, the turns to the way
and to angles to watch, the scope rules and ZBot's trigger, and every rule that walks a standing bot on.

#### Blocked

What the network draws can lead into a corner or a teammate, and it cannot tell a wall it
slides along from one that stops it. [`bot_brain_blocked.h`](../src/cstrike/regamedll/bot_brain_blocked.h)
counts how long a bot has held movement keys within 16 units of one spot; letting go for up to 0.2 s
does not stop the count. A bot that stands without keys is left alone, however long. After 1.5 s
the bot gets other movement keys, for 0.5 s or until it is 32 units away: along its route, if it
pressed more than 45° off that; then to the side nearer the route; then to the other side; then
back. Its view and its other buttons stay its own. Then its own keys count again and the count
starts anew. Nothing of this happens with an enemy in sight, in the freeze period, during a throw
or while the route steers a jump or a ladder.

People do hold keys on one spot: for more than 1.5 s about 10 times an hour (professionals) and
6 times (public servers), for more than 1 s about 20 times. A shorter limit would step in where
people simply stand and press.

A bot can also be carried to and fro. The swinging door of de_nuke at (306 -1310) stays open until it is
touched and closes then. It takes a bot that leans on its end along, is stopped by it at the wall, swings
open again and is touched again; one recorded bot was at it for 35 s. Such a bot moves, so it never held keys
within 16 units for 1.5 s. One that has held keys within 45° of one direction for 2 s, went 100 units
meanwhile and is still within 48 units of where that began is freed in the same way, along its route in any
case, and counts as free 48 units away, because the door alone moves it up to 43. In 17 hours of
recorded people this told of two moments.
Bots whose model draws no turns, the shipped one among them, are freed from this in the same way. For them
the test looks at the keys that are about to be pressed, also those of the route or of ZBot: past that door
the route presses nearly the way the bot pressed anyway, so to follow it alone would not free one. The log
counts it as `unstick`.

#### The file

| Record | Bytes | Layout |
| --- | --- | --- |
| Header | 256 | As version 1 up to the rate edges at offset 48, with version 2, header size 256 and as layer count the layers up to the logits (4); at 120 u32 past turns (up to 16), u32 aim edge count (up to 32), f32 aim edges in degrees from 128; right after them u32 number of log speeds (up to 16), u32 number of sums (up to 8), and for each sum u32 over how many decisions it goes (rising, from 1 to 16); then u32 number of inputs of places (0 or 30), u32 number of [habits](#models-that-draw-turns) (up to 8), for each u32 the feature that holds it (rising), u32 rows of habits (up to 65,536, 0 without habits) and u32 numbers for the [coordinator](#where-its-bots-went) (0 or 15); the rest is 0. A file without any of these has 0 there, so older files load as before |
| Normalization | 8 × features | f32 mean, then f32 scale; a scaled feature is held within ±30 |
| Layers | 8 + 4 × (in × out + out) each | As version 1: the ReLU layers and the one to the logits, then the two of the pitch: from the last ReLU layer's outputs and the 37 yaw bins to a ReLU layer (at most 512 wide), and from there to the 37 pitch logits. With inputs of places six more: for the looks and then for the sights two ReLU layers (from 20 inputs, at most 64 wide) and one to a single score |
| Habits | 4 × habits × rows | f32, one row after another |
| Coordinator | 60 or none | f32[15] |

Loading refuses what version 1 refuses, and also a decision interval outside 0.01 to 0.0625 s, aim edges that
do not rise, too many speeds, sums or habits, sums or habits' features that do not rise, layers of the wrong size
and a header whose rest is not 0. Every size is checked before it is used.

The trainers of these networks keep plain files of 32-bit floats.
[`tools/botbrain_turns.py`](../tools/botbrain_turns.py) makes a model of them:

```sh
python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel
python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel \
    --seconds 0.03125 --speeds 8 --sums 4 8 16
python3 tools/botbrain_turns.py weights.f32 std.f32 --output policy.bbmodel \
    --seconds 0.03125 --speeds 8 --sums 4 8 16 --shape shape.bin \
    --habits habits.f32 --habit-features 14 300 328 356 384
```

The first is for networks of 706 inputs that decide every 0.04 s, the second for those of 728 that
decide every 1/32 s, and the third for those of 758 that are told of places, with five habits: how much a
person turns, how often they change the forward and the side keys, how much they duck and how much they stand
still. `--plan` adds the numbers for the coordinator. The trainers' files do not say which they are: weights with another number
of inputs than the options ask for are refused, but a wrong `--seconds` is not noticed.

### Skill

`bb_bot_desc::skill` (`bb_skill`) says how good a learned bot is. Zero in every field
is the bot described above. The other values weaken its rules, not its model:

| Field | Range | Effect |
| --- | --- | --- |
| `reaction` | 0 to 1 s | How long an enemy is in sight before it exists for the bot, on top of what the model learned |
| `settle` | 0.1 to 1 s, or 0 for 0.1 | The time within which likelier turns toward an enemy do not pass it, if it is longer than the rule's own: 0.1 s for one in sight, 0.15 s for one just lost, 0.2 s for one the bot knows of. Turns that would pass it within that time, and turns away from it that are as fast, get their odds times (own / `settle`)² |
| `preaim_cut` | 0 to 1 | How much of the extra odds of looking where enemies show up goes away: the factors 4 of a threat place and 6 of a known enemy become 1 + (factor - 1) × (1 - cut), and the halved odds of holding the pitch there 1 - 0.5 × (1 - cut). At 1 the bot looks there as often as its model alone |

With a `reaction` above 0 an enemy in sight that the bot has not **noticed** yet is
**pending**. In sight means visible and in view, as the [observations](#observations-and-actions) have it.
A pending enemy counts as out of sight in the features and in every rule that goes by
them, and what the bot remembers of it stays as it was. Its time in sight runs from one
decision to the next if it was in sight at both. That time adds up over short breaks. It
starts again once the enemy was out of sight for half a second, was dead or was missing
from a snapshot. The features show an enemy with a clear line to the bot from outside
its view at 0; with a reaction they do not, and its time does not run. At 0 nothing is
ever pending. Teammates are always seen as before. What a teammate
[calls out](#coordinator) about a pending enemy does not reach the bot, unless the
team heard the enemy fire; about any other it does, at once.

A person who is shot turns round, also when the gun is silenced or too far away to hear.
With `bb_bot_hurt` the game tells the library which enemy hurt a bot. From its next decision on
a bot with a `reaction` knows that enemy as one its team heard fire: in the middle of its area,
not where it stands. Only nearer than 300 units, where that middle can lie in quite another
direction, it knows where the enemy stands. It notices the enemy no sooner for it, and so does
not fire sooner either, and its teammates learn nothing. For an enemy that the bot saw itself
within the last second, and at a `reaction` of 0, the call does nothing: a bot that is blinded
in a fight, or whose enemy steps into cover, goes on firing at where it saw it as if not hit.
The server makes the call for shots and the knife, but not for grenades and the bomb, which do
not show who threw or planted them.

The library is not told of steps: an enemy that comes up behind a bot with a `reaction` without
a shot stays unknown to its policy, unless a teammate calls it out. At 0 the policy sees such an
enemy as the model learned it, also behind the bot's back. ZBot hears steps as before.

`bb_bot_known_enemies` lists the enemies a bot has pending or knows, as of its latest
decision (`bb_known_enemy`): whether each is noticed or pending now, when it last was
noticed, and where the bot last knew it. For one it never knew it gives no place. The
dead are not listed. One that left the snapshot is listed as out of sight until it is
forgotten, after 5 seconds.

ZBot, which still runs under a bbot, looks for enemies itself, and so its fights, weapon
switches and scope would give away one the bot has not noticed. For a bot with a
`reaction` it therefore takes in only enemies the latest decision lists as noticed, and
none before the first decision after a spawn. It does not find another one in its search,
loses one it had as if out of sight, begins no fight with it, and neither draws a pistol
because one with a sniper rifle has it close or one with a shotgun has it far, nor gives up
a hiding place that it stands in. A bot with a knife does not follow it, and after half a
second goes to where it last saw it; one with a grenade in hand does not throw at it. The
adapter's zoom looks past it. Shots, steps, wounds
and the deaths of teammates reach ZBot as before, since people hear and feel those too;
they only begin no fight with somebody unnoticed. An enemy that dies in the bot's sight
stays seen, though the library no longer lists it. In a free-for-all (`mp_freeforall`) a
bot never overlooks players of its own team, whom the library does not take for enemies, so
ZBot sees those without the delay. With a `reaction` of 0 nothing of this applies.

ZBot fires sniper rifles, and at every level its shot also waits for the reaction time and
the attack delay of the bot's ZBot profile, so when it comes depends on the `BotProfile.db`
in use as well.

A longer `settle` makes a bot turn onto enemies more slowly; it adds no aim error of its
own. The second half of the rule, lowering the odds of fast turns, is what slows it: the
policy prefers those, and with only the first half a longer time raised fewer slow ones
and bots turned faster. It lowers them to both sides, since a bot whose turns toward the
enemy alone grew rarer swung back and forth more. A rate bin counts by its slowest rate:
it is fast if the view would turn further than the enemy is off within `settle` at that
rate, toward it or away. Holding still keeps the share the model gave it, and once
`settle` is longer than the rule's own time the slowest bin on either side never counts
as fast, however near the enemy is, so the bot still arrives.

With the policy of December 2026 and an enemy standing 31° to the left at 175 units,
half the bots had it within 2° after 0.19 s at 0.1, 0.22 s at 0.2, 0.28 s at 0.3, 0.38 s
at 0.6 and 0.53 s at 1, turning back 0.3 to 0.6 times on the way. Their first shot came
hardly later, after 0.22 s rather than 0.19 at 0.3. The policy can be so sure of a fast
turn that the rule hardly slows it: with the enemy as far to the right it took 0.19 s at
0.1 and 0.25 s at both 0.3 and 1. From about 0.4 on the last degrees are a slow creep.

The factors for an enemy in sight and one just lost do not change with skill. What a
route's lookout picks changes with `reaction` alone: it leaves out where the team saw a
pending enemy, and takes one the team heard fire to be in the middle of the area there.
In the server a bot with a `reaction` begins to turn to such a place only on a command
that carries a new decision, since an enemy that stepped out after the last one is not
known to be pending yet. `bb_bot_set_skill` changes the skill of a bot from its
next decision on. The bot keeps what it saw, its random generator and its timers, and
`bb_bot_forget` leaves its skill. An enemy it has noticed stays noticed when `reaction`
grows, and a pending one is noticed as soon as its time in sight reaches a shorter one.
Both `bb_bot_create` and `bb_bot_set_skill` refuse a value out of range or not finite
with `BB_INVALID_ARGUMENT`; the bot then keeps the skill it had.

On a server only [bbots](#zbot-or-bbot) have a skill. It comes from the line of their
`bot_difficulty`:

| Setting | Default |
| --- | --- |
| `bbot_skill_easy` | `reaction 0.30 settle 0.30 preaim 0.25 vary 0.20` |
| `bbot_skill_normal` | `reaction 0.17 settle 0.20 preaim 0.50 vary 0.20` |
| `bbot_skill_hard` | `reaction 0.08 settle 0.14 preaim 0.75 vary 0.20` |
| `bbot_skill_expert` | `reaction 0.00 settle 0.10 preaim 1.00 vary 0.00` |

`preaim` is 1 less `preaim_cut`, and `vary` (0 to 0.5) is the share by which single bots
lie above or below the other three. Which way a bot goes depends on its id, so it stays the
same while the bot is in the game. The words may come in any order, and one left out keeps
its default. A line with a mistake counts as a whole for nothing: the defaults apply, and the
console names the setting and the mistake once, when a bbot of that level spawns. Settings
count from a bot's next spawn on. How the levels compare was
[measured](#the-four-levels). Expert is the learned bot as it is, without a skill. While
`bot_brain_rollout` records, all bots play like that.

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

Most recordings come from a few maps. `--balance-maps` lets the others count
more: a map with h hours of training samples counts as √h, but a recording is
drawn at most four times as often as one of the largest map, so that a few
recordings are not learned by heart. The share of every map with and without
the option is printed before training starts.

```sh
python3 tools/botbrain_train.py --balance-maps --same-map de_cpl_mill=de_clan1_mill --output policy.bbmodel \
    --validation-inputs valid/ -- train/
```

- An epoch still draws as many samples as there are, so `--check-every`,
  `--patience` and the learning rate's schedule mean what they mean without
  the option. It is no longer one pass over the data: a sample of the largest
  map comes less than once an epoch on average, one of a small map up to four
  times, and over the epochs all samples of a map come equally often. Copies
  of a sample lie about a quarter of an epoch or more apart, so they share a
  shuffle buffer only when the training set is no larger than a few buffers
  (131,072 samples each).
- Only the drawing of training samples changes. Validation and `--evaluate`
  losses, the standardization and the starting biases are not weighted, so
  runs with and without the option can be compared by their validation losses.
  Their training losses cannot: those are of the samples drawn.
- Training files hold the name of their map, not its checksum. Names that
  differ only in upper and lower case are one map, and so are versions of a
  map under one name. `--same-map` joins two other names of one map; it may be
  repeated, and a name that no training or validation file has is an error.

Three runs were compared by the loss without the previous decision, on 155
held-out matches and on 15 of de_cpl_strike, which none was trained on. Against
the old maps alone, all maps (480 h for 451) cost nothing on the shipped maps
(-0.14 to 0.00 %) and gained 0.8 % +- 0.3 on de_cpl_strike, part of it perhaps
practice without a threat map, which that map lacks. Weighing small maps more
did not help: on de_cpl_strike 0.6 % +- 0.3 worse than all maps as they are.

The first two runs were trained again with a second seed. On de_cpl_strike, the
map neither saw, more maps helped again: by 0.6 % +- 0.4, and by 0.7 % +- 0.3 over
both seeds. That is more than the seeds of one run differ (0.2 % at most), but
under the 1 % set beforehand as a difference that counts. On the shipped maps they
cost nothing with the second seed either, -0.10 to -0.02 %. That leaves out one
recording of de_dust2, with which that map is 1.2 % +- 2.5 worse: about a second of
it, five enemies crouch-jumping close by, gives losses of up to 10,000 a row.

A non-finite loss stops training with an error. Features that never change in
training get scale 0, so values the training set never showed cannot push a
model around.

So does a rare flag: a feature that is only ever 0 or 1 and is set in fewer than
1,000 training rows or in fewer than 3 training recordings. The trainer prints
the names of the flags it ignores. A few rows teach a flag nothing, but its
weights grow all the same: a pistol held in about 130 rows of two recordings
raised the loss of a test recording that shows it from 2.9 to 70. A model from
fewer than three recordings therefore knows no flags at all. The scales are part
of the model, and `tools/botbrain_rl.py` keeps those of the policy it starts
from, so self-play does not bring a rare flag back.

#### Unknown weapons

The flags `weapon0` of the other players, "weapon not known", are ignored by name,
however often they are set, and the trainer prints their training rows. In
recordings they mark some enemies in plain sight, about 4,400 rows of 480 hours
for the first enemy. In games they mark enemies that a teammate called out: the
first enemy in about 18 % of a bot's decisions, one of the others in about 7 %.
What a model learns from the one is noise for the other.

Ignoring the flag is not enough: a model has learned that every enemy it remembers
has some weapon, and none at all is new to it. So always correct a trained model
with `tools/botbrain_correct.py` before it plays or starts self-play:

```sh
python3 tools/botbrain_correct.py policy.bbmodel corrected.bbmodel
```

It writes a new file and never changes the one it reads. The corrected model takes a
player whose weapon is not known for one with a rifle, whether training ignored the
flag or, before it did so by name, learned from it. Decisions without the flag do not
change. A slot whose rifle is ignored as a rare flag is left ignored, which the tool
says, and a model that was corrected already is refused. `--ignore` ignores the flags
instead.

Self-play takes the corrected weights as a start only: the flag has weights of its own,
which then learn from bots' play apart from the rifle's. Two things have to be right:

- Correct the model of `--reference` as well. An uncorrected one pulls the policy back
  to what it made of the flag: over a sample of self-play, a corrected policy began at
  a KL of 1.5 per decision from its uncorrected self, where 0.05 is the target.
- Begin with a new state file. The value network in an old one reads the features by
  the scales of the policy it was trained with, and the correction changes those.

This is the mean loss without the previous decision on 32,446 held-out rows with a
remembered enemy out of sight, before and after `weapon0` replaces the weapon of the
first enemy, or of all such enemies, for a model that learned from the flags and for
the one that self-play made of it:

| Model | Known | First as it was | ignored | rifle | All as they were | ignored | rifle |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Trained | 5.65 | 6.09 | 5.84 | 5.64 | 10.30 | 5.91 | 5.67 |
| Tuned | 6.14 | 6.44 | 6.17 | 6.15 | 11.14 | 6.23 | 6.19 |

Samples stream from the memory-mapped files in shuffled
blocks, so memory use stays bounded whatever the corpus size; one epoch over a
million samples takes a few seconds with Accelerate's BLAS on an Apple
M-series machine.

The `--evaluate` modes of the trainer and of `demo2snap` report the same mean
losses for the same files; matching numbers show the server evaluates the
model the trainer built. Both refuse a model of version 2, which decides by past turns too.
The trainer skips duplicate and empty files there
too, so compare them on distinct files. One decision costs about 10 µs to observe, and
14 µs to evaluate with hidden layers of 512 × 512 on an Apple M-series core. The
library adds up the inputs of a layer for all its outputs side by side, leaving
out inputs of 0. Each output's sum still runs in the order of its inputs, so
this changes no bit of a result; one output at a time took 193 µs.

The trainer mirrors the feature layout constants it uses from `features.h`
for one feature version and refuses files of any other.

### Replaying a recording

`demo2snap --replay` shows whether a change to the library changes how a learned
bot plays. It puts a bot in the recorder's place in every frame of a recording,
through the interface servers use, and writes what it does to a text file:

```sh
build/demo2snap/demo2snap --replay policy.bbmodel match.bbsnap maps/ before.txt
build/demo2snap/demo2snap --replay --rollout before.bbroll policy.bbmodel match.bbsnap maps/ before.txt
```

Two builds that write the same files for the same input play alike in it, to the
last bit. Compare the [rollout](#rollout-file) too: the text shows only what the
bot did, and a small change of the odds seldom changes that, while the rollout
has what the bot saw at each decision and how its rules shifted the odds. It is
about 40 MB for a match, and recording it changes nothing of what the bot does.
A bot with a model of version 2 writes no rollout, so `--rollout` refuses one.
The bot has the temperature, the onset, the rules left out, the mode of looks and the stops that servers give it
by default, and its route their default movement flags. The maps directory is the one `--train` takes. The
coordinators use the model `coordinator.bbteam` in the policy's folder, and the bot the looks in `looks.bbintent` and the
[stops](#stops) in `stops.bbstops` there, with `<map>.bbopen` from the maps directory. To replay an
older policy without them, keep it in a folder without those files. A model that is told of [places](#places)
gets the map's table, `<map>.bbplaces`, from the maps directory if it is there; one that does not fit the map
ends the replay. For other models that file is not read. The tool says whether it
found those and the map's threats, whether the model was told of places `by table` or `by shape` (or `not
used`), and for how many decisions the bot had a
threat place to watch, an enemy in sight, one it had just lost, one it knew of,
a lookout point, a way to where the coordinator sent it, a teammate to support
and a bomb site to rotate to, or was where people stop more or less often: files that are equal
say nothing about a rule whose count is 0. `--seed` changes the bot's seed, 1.

Each frame is one line:

```
<frame> <time> <d or -> <view angles, forward, side and up move> <buttons> <impulse> <msec> look <point> support <point> rotate <point>
```

Numbers after the first are hexadecimal, times, angles, moves and points the bits
of 32-bit floats. `d` marks a new decision, a command of `none` a frame without
the recorder, and a point of `-` that there is none. The last two are the
coordinator's answers, which the bot of a replay does not follow. A replay's coordinators go by their own
model alone, not by [where bots went](#where-its-bots-went).

It is no test of how well a bot plays, since what the bot does leads nowhere: in
the next frame it stands and looks where the recorder did. Both coordinators
hear of all players every 0.1 s. A recording leaves out living players the
recorder could not have seen; for the coordinators they stand where they last
were, or a round would end as soon as no enemy was near.

Equal files say nothing about:

- what recordings do not hold: gunfire of others, smoke and flashes, the freeze
  period, a loose bomb and who carries the bomb, hostages, and weapons' speeds
  (the bot's route always counts on 250 units a second, on a gun at hand, and on
  nobody disturbing it);
- what the coordinator answers besides a destination, support and rotation:
  executes, bomb and hostage roles, retakes;
- what the replay never calls: `bb_world_new_round`, `bb_world_set_players`,
  `bb_world_set_brushes`, `bb_route_push` and `bb_route_rest_lookout`, and with them
  turns on ladders, breakables, lifts and blocked ways; nor `bb_bot_overrule`, after which
  a view the host turned does not glide on, nor `bb_bot_ran`, which tells a bot that draws turns
  what the game made of its commands. It loads no learned ways,
  and asks for a lookout point in every frame, where a server asks seldom;
- the bot's own view: a server shows the bot the view its last command left it
  with, the replay the recorder's;
- the rules of the server around the library.

### Comparing models

`tools/botbrain_compare.py` compares models by their losses on recordings that
none of them was trained on:

```sh
python3 tools/botbrain_compare.py --models old.bbmodel new.bbmodel --matches split.tsv \
    --leave-out 3ace3e13 --table losses.tsv -- valid/ test/
```

Recordings differ much more from each other than models do, so it compares
recording by recording. For every model after the first it prints, by map and
over all, how many per cent its loss lies above the first model's, without and
with the previous decision, and the 95 per cent range of that. Read the numbers
without the previous decision; a difference is real when its whole range lies on
one side of 0.

- Recordings of one match err together, so the range is taken over matches.
  `--matches` names a tab-separated table with the columns `sha1`, the
  recording's file name, and `match`. Without it each recording counts as a
  match of its own.
- The range covers the choice of recordings, not the chance in training: two
  runs that differ only in `--seed` can differ by more. Train both models once
  more with another seed when a small difference matters.
- A map with a few matches has a wide range, or none (`?`) with a single one.
- `--leave-out` adds a second set of numbers without the recordings named. The
  recordings with the highest losses are listed at the end: one of them can
  decide a map.
- `--table` writes the losses of every recording.
- When a loss is not finite, it names the recordings and models after writing the
  table, compares nothing and ends with an error.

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
`--target-kl` (0.05). `--key-reference` names [another one](#keys-in-and-after-fights)
for the keys in fights, with a weight that does not adapt. The value network
and the KL weight carry over between iterations in `--state`.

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

A single decision does not show a bot that stops and goes again. With
`--style-counts` (off by default) the discriminator also sees how often in the
last 0.5 and 2 s the view turned back and the forward and side keys were let
go, pressed again within half a second, and turned round. Demos exported before
28 December 2026 hold a decision every 0.044 s and bots make one every 0.031 s,
which alone gives bots a quarter more turns back, so both are looked at every 0.05 s. The same play held at the
other's interval is then told apart with an AUC of 0.52, where counts of every
decision gave 0.65. Decisions with less than 2.55 s of play before them, 6 % of
the bots', are paid nothing.

Whether the counts help depends on the policy. They were first measured on the
39th iteration of a run without `--rates`, whose bots pressed forward again 16
to 17 times a minute and players 10 to 11, with the trainer's defaults and
`--style-epochs 3`, against about 100 held-out recordings of professionals and
35 of public servers:

| The discriminator sees | AUC | Letting go of forward, pressed again within 0.5 s | Pressing it again |
| --- | --- | --- | --- |
| One decision | 0.778 | -0.025 to +0.01 | -0.035 to +0.02 |
| With `--style-counts` | 0.803 | -0.06 to -0.09 | -0.05 to -0.10 |
| With `--style-seconds 2` | 0.875 | +0.02 to +0.04 | -0.04 to -0.06 |

The last two columns are what the style reward adds to a decision's advantage
over the other choice, in standard deviations of the whole advantage, with no
enemy in sight, over seeds and sets of games. A single decision pays about
nothing for either; the counts charge for both. The means of `--style-seconds`
tell more, mostly from crouching and jumping, but pay bots for letting go. The
counts hardly changed what turning the view back was paid.

A policy whose chances to start and stop were fitted with `--rates` has little
left to learn from them. After 3 and 10 iterations of such a run bots pressed
forward again 10.5 to 10.7 times a minute, players 10; the counts raised the AUC
by only 0.012 and 0.015, and paid bots for pressing it again (+0.015 to +0.08)
instead of charging them. Those bots did turn the view back more often, 44 to 46
times a minute against 32 (professionals) and 39 (public servers), but the
counts charged only 0.01 to 0.02 for it where a single decision paid 0.01. So
measure on rollouts of the policy at hand first, with several seeds, and use the
counts only if its keys change clearly more often than players' and pressing
again is then clearly charged. The trainer logs the changes a minute of both. No
policy has been trained with the counts yet. By estimate they take a few seconds
and 0.5 GB more an iteration.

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
compares with the demos of its `--maps`. The model to start from, and the one of
`--reference` when it is another, have to be [corrected](#unknown-weapons) first.
`--start-pause` (0) starts the servers that many seconds apart; each plays `--seconds`.
A server that has opened no recording 30 s after its start is started again, once. About one start
in 170 froze while Steam's library started, before a map was loaded.

At `-timescale 4` a server reached about 98 frames a second, 41 ms of game
time each, rather than players' 10 ms; at 2 with `sys_ticrate 200` it kept
10 ms frames. Thirty-two such servers used about 15 % of an 18-core
M-series machine and recorded about 2.4 million decisions in 180 s; an
iteration of training over them took about 75 s.

The trainer shares its work among `--threads` (4) threads, about three of them
busy on average, and takes a little under half as long as with one thread before.
Eight threads were no faster. Every batch is cut into four parts whatever their number, and
the parts are added up in order, so a policy comes out the same to the bit with
one thread or many.

#### Chances to start and stop

A policy draws every decision anew, 32 times a second, so a small error in a chance
shows as a bot that fidgets. In the bots' own situations a policy after 20 iterations of
self-play on six maps ("round 20") started to turn, strafe or let go of forward 1.5 to 2
times as often as people, with no enemy about, and opened fire over three times as often
at an enemy beyond 900 units. `tools/botbrain_rates.py` moves these chances to people's
by training, where rules on the odds did it before.

`table` reads from demos how often people leave what they do, by situation: quiet, quiet
with a wall within 80 units ahead, an enemy known, one out of sight for less than 2 s,
one in sight. An enemy that a teammate called out counts as known, not as just out of
sight: one whose weapon is not known, or that stands still and was last heard of half a
second ago or more, as every callout does. Demos have no callouts, but the same is asked
of people's enemies, which moves 7 % of what was just out of sight for them (0.25 % of
all their decisions). In four files of the bots' it moves nearly half, most of it
callouts, and what is left there the bots had all seen themselves. The pitch is read by
its speed and whether the view turned. Fire is read with an enemy in sight, by distance,
by aim error and by whether the bot fires, fired less than a second ago or did neither:
beyond 1,300 units and 1 to 5 degrees off, professionals fire again within a second
about four times as readily as they open fire. People's decisions are 32 to 60 ms apart
in demos, 44 on average. What one of them chose is what they did until the next, so its
length is the gap that the next row tells, and a row whose next is missing is left out.
The chance for one of the bots' (1/32 s) is that of the likeliest constant rate in each
cell, which keeps the number of changes a second. A cell with fewer than 300 decisions
is left out, and its odds stay as they are. With `--group`, professionals and players of
public servers count by weight in every cell, however many recordings there are of each.

Turning, forward and side are read by what is held and for how long, and by more:

- **How fast the view turns**: under 35, up to 150 or over 150 degrees a second, on or
  against the present turn. The table was without this first (version 3). A run of 20
  iterations with it kept how often turns began and ended, but turns grew faster and so
  longer, and bots swung back by 10 degrees and more within a second 47 times in ten
  minutes instead of 25 (professionals 19, public servers 36). With the speeds of the
  policy before the run and all else of the one after it, a replay gave 22 instead of 42.
- **The turn before a rest** of less than a second: under 10, up to 30 or over 30 degrees,
  and whether the next goes back or on. The policy's inputs tell how long the view has
  rested, not how it turned before. Its guess from all else is nearly as good as with
  that turn known (AUC 0.67 against 0.69 for back or on), so a fit moves the mean here
  but cannot make the policy remember.
- **Keys held in vain**: for 0.1 s or more toward a wall within 60 units, slower than 40
  units a second, nobody in sight. Held for 0.1 to 0.25 s there, forward or back is let go
  3.5 times a second by people and 1.8 times by bots; forward alone 2.5 times by
  professionals, 2.9 by public players and 1.1 by bots. After a second the difference is gone.
- **Whether a key of the other pair is held**. With an enemy in sight people start to
  strafe from a stand at 1.6 to 1.8 a second and while they hold forward at about 4;
  bots did at 1.3 and 8, right on average and standing too much.
- **The last shot**, for forward and side: the attack key is down, was up to 0.3 s or up
  to 3 s ago, or longer. With an enemy in sight people leave a stand 1.3 times a second
  while they fire and two to three times after it. Self-play came to stand on after a shot
  where people go again, and without this axis (version 4) the mean over all of them
  looked right. Demos and bots tell it by the same two inputs, the attack key and for how
  long it is down or up, so a knife or a grenade counts as well.
- **The pace**, for forward and side, where the last shot was more than 3 s ago and no enemy
  is in sight or just gone: up to 60, up to 160 or over 160 units a second. Within a tenth of
  a second of letting go of every key people press a side key again 12 times a second at a
  run and 3 times at a stand. Without this axis (version 5) the mean over both was asked of
  bots who ran, and [they braked for nothing](#keys-in-quiet). What is asked for in fights is
  the same as without it. Of the 1,512 cells of either key about 930 have their own 300
  decisions; 368 more of forward and 396 of side take the chances of all shots and paces
  together.

The time before a round, when nobody can move, is a situation of its own for yaw and
pitch, and the keys, which do nothing then, are left out. It is 17 % of professionals'
decisions and 6 % of public players', and 6.5 % of the bots' in self-play, whose servers
have an `mp_freezetime` of 3. For both it is told from the same inputs, since demos do not
mark it: the round's clock below 24 s, a speed below 5, a spawn within 500 units and no
enemy known. That finds 97 % of the bots' decisions in the first 3 s of a life. Bots
looked round there as they do in a round: at the end of the run above they answered a turn
of 10 degrees with one back 175 times in ten minutes of it, professionals 31 and public
players 40 times. People turn a third as fast then, and much alike whether 3 or 10 s are
left, so their longer waits count too.

Where a person's goal lies is not a part of the table: bots seemed to start walking
toward a goal elsewhere 2.3 times as often as people, but three in four of people's rests
of 2 s and more there were waits for a round. Without them people started at 0.54 to 0.67
a second and bots at 0.27 to 0.49. A demo's goal is also where the person was seconds
later, so to have one elsewhere means to start.

Tables of version 5 and older are refused. Make them anew, which takes half a minute:

```sh
python3 tools/botbrain_rates.py table --output rates.npz --recordings 1500 \
    --rows 10000 --group pros 1 demos/train --group public 1 demos/public
python3 tools/botbrain_rates.py fit --rates rates.npz --policy policy.bbmodel --output fitted.bbmodel \
    --humans demos/train --ignore-offsets -- rl/run1/iter-39
```

`fit` finds for each cell what to add to the log-odds of a change so that the mean
chance over the bots' decisions in it is people's, by a factor of at most `--limit` (6),
and trains the network toward those odds. Only parts that were the policy's count. The
odds are those the bots drew from, with the recorded offsets, so the network learns only
what the rules leave to do. For play with the rules on starting and stopping left out
([`bot_brain_odds_off 15`](#zbot-or-bbot), the first four), that is as it should be:
what other rules added still counts. For play recorded with rules that will be off,
`--ignore-offsets` judges the network alone; it leaves out every rule's offsets. `merge`
and `show` take both kinds of rollouts the same way. Decisions with an enemy in sight
are drawn first, since bots have few of them, and with them those up to 3 s after a shot,
up to half of all. For the keys, those after a shot with nobody in sight count eight
times, and so do keys held in vain, which are rarer still.

Below the table by situation `fit`, `show` and the trainer print how often a second a
stand is left, by the last shot, for quiet, just gone and in sight. That is where
self-play drifts first. The last policy of a run of 20 iterations with a table of version
4, on play of its own run, beside people in the same cells:

| Leaving a stand, a second | Firing | Up to 0.3 s | Up to 3 s | Longer |
| --- | --- | --- | --- | --- |
| Quiet | 0.42, people 2.16 | 1.76, 3.46 | 1.45, 2.10 | 2.46, 2.37 |
| Just gone | 1.18, 2.79 | 4.41, 4.71 | 3.51, 3.43 | 5.61, 3.84 |
| In sight | 0.68, 1.23 | 1.94, 2.01 | 3.76, 3.00 | 6.10, 3.55 |

`--parts view` or `--parts keys` moves only the view or only the keys, walk and buttons,
and holds the rest to the odds it had. `--turn-back 0.5` asks for only that share of
people's quick turns back, of 35 degrees a second and more, while nobody is in sight;
what is left goes on turning or resting. It is there because a person turns back for a
reason, and a policy that draws each decision anew turns back at the same rate without
one, and swings more. The printed table shows people's own chances either way.

Three in ten decisions of every batch (`--held-share`) are people's, to keep the network
good in their situations. There it is held to its old odds, moved a quarter of the way
(`--held-correction`) to people's chances in the same cells. Old odds alone are too high
for a bot: a policy learned what people do in 44 ms and is asked every 31 ms. With 0.43
of a batch held to them, a merged network started to turn 3.63 times a second in quiet,
where professionals did 3.29, and to strafe 1.89 times rather than 1.66. With a fifth,
moved all the way and without those in sight of an enemy drawn first, it came to 3.27
and 1.71, but its loss on held-out people rose by 2.1 % for the forward key. Part of
that rise is only the 44 ms that the loss is measured over. The defaults keep every
part's loss within 1 %. The correction supposes that the rules on starting and stopping
are off: were they on and their offsets counted, people's decisions, which have no
offsets, would ask the network to do the rules' work as well.

`merge` trains one network to the yaw and pitch of `--view` and the keys, walk and
buttons of `--keys`, both corrected. Both must standardize their features alike. `show`
only prints the table. The one below is a second, on four games that no fit saw, with a
table of version 3. They were played by the last policy of that run, after 39
iterations, with the rules on. Each column is what its network alone would do in the
situations of that play, not in those its own play would lead to. "Merged" has the view
of round 20 and the keys of the demo policy, once by the chances of professionals alone
and once by those of professionals and players of public servers, half and half:

| | Round 20 | Demo policy | Merged, professionals | Professionals there | Merged, both | Both there |
| --- | --- | --- | --- | --- | --- | --- |
| Start turning, quiet | 4.89 | 4.34 | 3.46 | 3.29 | 3.79 | 3.67 |
| Let go of forward, quiet | 1.08 | 0.85 | 0.69 | 0.66 | 0.72 | 0.68 |
| Start strafing, quiet | 3.28 | 2.64 | 1.81 | 1.66 | 1.95 | 1.80 |
| Start turning, enemy just gone | 6.41 | 5.91 | 5.26 | 5.78 | 5.41 | 5.87 |
| Let go of forward, enemy in sight | 6.18 | 2.27 | 2.14 | 2.16 | 2.17 | 2.16 |
| Open fire beyond 900 units | 2.83 | 1.45 | 0.90 | 0.83 | 0.91 | 0.83 |
| Fire again within a second there | 12.35 | 6.43 | 3.55 | 3.63 | 3.57 | 3.63 |

On 116 recordings of held-out professionals, the loss of the merged networks was that of
round 20 for the view, or 0.1 to 0.4 % less, and that of the demo policy for the keys
and buttons to within 1 %: 0.7 % more for forward, 0.5 to 0.6 % for side and 0.9 % for
fire. Round 20 fitted alone still lets go of forward 3.69 times a second with an enemy
in sight. The shares of the time that the table ends with are those the chances lead to
if the situation lasts. This is all recorded play: how these networks do in games is not
measured here.

The table of version 4 was tried on a policy with the view of the start of that run of 20
iterations and the keys of its end, and on the end itself. It was fitted on iteration 18
and judged on iteration 19, on de_dust2 and de_inferno. The view was replayed: the body
went where it was recorded, the policy's own turns fed its inputs, nobody was in sight.
Such replays gave 22 to 24 swings in ten minutes where games gave 25 to 27, and 42 to 46
where games gave 47:

| In ten minutes | Merged | Fitted | Fitted, `--turn-back 0.5` | End of the run | The same, fitted, 0.5 |
| --- | --- | --- | --- | --- | --- |
| Swings of 10 degrees back | 22.0 | 29.5 | 23.8 | 42.5 | 30.9 |
| Single turns of 10 degrees back, before a round | 211 | 98 | 84 | 187 | 97 |
| Bursts of small turns back | 2.1 | 2.4 | 1.5 | 4.7 | 1.9 |
| Turns of 45 degrees and more, a minute | 7.4 | 11.6 | 10.8 | 10.0 | 11.4 |
| Degrees off at first sight, median | 7.0 | 7.2 | 6.7 | 6.5 | 6.6 |

The spread over the 12 servers is about 1 for the swings, and 6 to 20 for those before a
round. Fitted on both iterations with `--turn-back 0.5`, swings went from 28 to 32 on the
other four maps, to 24.4 on these two, and before a round to 90. The merged policy's loss
on held-out professionals fell by up to 0.4 % or rose by at most 0.1 %. Of keys held in
vain, one fit moved the chance to let go a quarter to two fifths of the way to people's
within the first half second; strafing on while forward is held went from 6.9 to 5.2 a
second (people 3.6). A replay of the keys alone showed no fewer presses again within
half a second: forward 14 a minute as before, side 49 instead of 45. A replay cannot
tell what the keys do to the way, how enemies answer, or what the rule for corners does,
and the play was that of other policies.

`tools/botbrain_rl.py --rates rates.npz` fits the policy of every iteration after the
policy epochs, on up to 700,000 of the iteration's decisions, with `--humans` as the
people it is held on. `--human-weights 1 1` has the style reward draw as many decisions
from the first path of `--humans` as from the second, however many each holds. It counts
the recorded offsets, so its rollouts are to be played with the rules on starting and
stopping left out (`bot_brain_odds_off 15`). `--rate-parts` and `--rate-turn-back` are
the fit's `--parts` and `--turn-back`. The fit takes about 25 s. The KL to the
reference that sets the penalty is still that of the policy epochs. With `--target-kl
0.1` the penalty had fallen to a tenth by iteration 8 of the run above, and the swings
grew from then on, so the default 0.05 is the safer choice with this fit as well. With it
a falling `kl weight now` is no warning: the trainer lowers the weight only while the KL is
below half the target, and as that run passed 0.025 in its sixth iteration, the weight
would have stopped at 0.013. Watch `kl to reference` of the last policy epoch instead:
above twice the target, 0.1, the policy has left the band it is to be held in.

One iteration of the trainer from the policy of iteration 19, on six of its files, took
the replayed swings from 42 to 37 with the table of version 3 and to 32 with this one,
still without the time before a round, and `--rate-turn-back 0.5`. Of the rewards, the
style reward pushed swings up and the charge for long looks (`LookCost`) down; past 60
degrees stopping and turning back raised the advantage alike, so that charge needs no
change for this.

Neither the fit nor `--rate-turn-back` stops that growth alone. In a trial on recorded
play, eight iterations with four times the learning rate, paid only by the style reward,
took the replayed swings from 23.5 to 28.8 in ten minutes with the table of version 3,
to 26.9 with this one, also without the time before a round, and `--rate-turn-back 0.5`,
and to 23.5 with 0.3, each to within 1.5. So watch the swings while a run goes on. Four
iterations of the trainer itself on recorded play, at its usual rate and with the whole
table, left them where they were, at 24.6 after 24.4, and took those before a round from
90 to 44. `--epochs 0` leaves out everything but this fit, and the state file stays as it
is.

#### Keys in and after fights

In iteration 18 of a run of 20 bots stood still 41 % of the time with an enemy in sight
and 31 % of the five seconds after, people 30 and 18 %. The policy learned from demos
does better after a sight, but the reference of a run is often its own start, which keeps
what earlier runs added, and the weight of its KL falls to little. `--key-reference`
names a second reference for the forward and side keys alone, while an enemy is in sight
or just gone and up to 3 s after a shot. There it takes the place of `--reference` for
these two heads. View, fire and all else stay with `--reference`.

Use it in a fit, to make a policy to start from. For self-play from that policy the table
alone is the better choice, [as measured below](#key-reference-in-training).

- `--key-weight` (1) is its weight. It stays as it is, and its KL counts neither for
  `kl to reference` nor for the weight that follows it. The trainer prints it as
  `keys in fights`.
- `--key-seconds` (0.044; 0.031 for training files made since 28 December 2026) is how
  long the decisions were that the policy learned from. Its
  chance to leave a key within that time becomes the one of the same rate within a bot's
  1/32 s, 29 % lower where it is small. The input that tells the time between decisions
  does not do this: told of 31 ms rather than 44, the policy left forward keys 4 % less
  often and side keys 2 %.

`tools/botbrain_rates.py fit --key-reference demos.bbmodel` teaches the same keys once, to
make a policy to start a run from. The table is fitted on top of them in the same step:

```sh
python3 tools/botbrain_rates.py fit --rates rates.npz --policy policy-20.bbmodel \
    --key-reference demos.bbmodel --turn-back 0.5 --rows 1000000 --epochs 8 --rate 3e-4 \
    --output start.bbmodel --humans demos/train demos/public -- rl/run1/iter-19
```

It was judged by a replay of iteration 18, which the fit had not seen: keys, their holds,
speed and fire are the policy's own, view, enemies and way the recording's. A replay
stands less than the game did (31 against 41 % in sight), so compare its columns with each
other only:

| Standing, % | Policy 20 | Table alone | With `--key-reference` | Demo policy |
| --- | --- | --- | --- | --- |
| Enemy in sight | 30.7 | 28.7 | 26.5 | 31.1 |
| 0 to 5 s after | 24.9 | 20.4 | 18.7 | 16.2 |

Two standard errors of a change are 0.5 to 1 point. Fitted on iteration 18 and judged on
19 the changes were the same, 4.8 and 6.3 points, but the share after a sight ended at
21.1 %, from 27.4. The loss on held-out professionals and public players fell by 9 % for
forward and by 7 % for side, and rose by less than 1 % for any other part as a whole;
that of reload with an enemy in sight, which is tiny, rose by 2 to 4 %. Forward let go and
pressed again within half a second went from 31.9 to 33.4 times a minute, in fights to
about people's 38 and elsewhere by one, and the same of the side keys from 72 to 77, where
people have 59 to 63: a step away from them. More epochs on more rows bring that down, but
also the change in sight to 3 points.

A second replay, written apart from the first, played whole lives of all of iteration 18,
with the speed lost to hits and walls:

| Standing, % | Policy 20 | Start | Change, 95 % |
| --- | --- | --- | --- |
| Enemy in sight | 33.6 | 29.4 | -4.2 (-5.2 to -3.0) |
| 0 to 5 s after | 27.4 | 19.5 | -7.9 (-8.7 to -7.1) |

Slow steps near teammates stayed as they were. Two things moved away from people:

- After a sight bots walk toward the last seen enemy more. Their speed toward it was 23 to
  30 units a second and rose by 4 to 10; professionals have 16 and public players 24. This
  is from a replay set back to the recorded place every 3 s. Whole lives, which drift far from
  it, show no clear change.
- With no enemy or shot for 5 s, side keys are let go and pressed again 79 times a minute,
  5 more than before; people have 56 to 63.

##### Key reference in training

With the demo policy as `--key-reference`, real steps of the trainer from that start, on
recorded play, raised standing with an enemy in sight by 1.3 to 1.8 points against the table alone, which left it
where it was after two steps. After a sight it was 0.9 points higher. The demo policy itself
stands more in sight than the start, 31.8 against 29.1 %, so it takes back part of what the
fit gained. All of this is one seed.

So train with the table and without `--key-reference`. To guard against drift, name the
start itself, with `--key-seconds 0.03125` since its decisions are a bot's: standing in sight
then differed from the table alone by 0.4 points, less than the error of 0.6.

An earlier trial, eight iterations on recorded play with four times the learning rate, agrees:
in sight +0.1 points with the table alone and +1.4 with the demo policy as well. That did hold
the keys nearer to held-out people (a loss 5.5 % above the start's for forward in fights, not
8.8 %). The table of version 4 let standing after a sight return by 2.4 points and that after
a shot by 4.1; with the last shot in the table neither rose. Without any table the policy came
to stand far less, not more, so trials on recorded play do not show the drift of self-play.

##### Results in games

Four sets of 12 games of 20 minutes, three on each of de_dust2, de_inferno, de_nuke and de_train, five bots against
five at Expert:

- **Start**: the policy fitted above, without looks;
- **Looks**: the same with [looks](#looks) and the hand that brakes;
- **Trained with looks**: policy 20 of a run from that start [with looks on](#self-play-with-looks-on);
- **With sights**: that policy, whose looks also know
  [where enemies come into sight](#where-enemies-come-into-sight), but not yet how likely one comes at all.

The rows are those of the [report](#measuring-bots) and of the [tells](#what-gives-them-away), with two standard errors.
The detector's three and the three of likely places are without de_train, where the list has no people:

| | Start | Looks | Trained with looks | With sights | Professionals | Public players |
| --- | --- | --- | --- | --- | --- | --- |
| Told by movement | 0.676 ± 0.012 | 0.680 ± 0.008 | 0.690 ± 0.005 | 0.675 ± 0.008 | | |
| Told by turning | 0.801 ± 0.007 | 0.741 ± 0.008 | 0.740 ± 0.008 | 0.740 ± 0.004 | | |
| Told by everything | 0.827 ± 0.007 | 0.845 ± 0.006 | 0.851 ± 0.009 | 0.839 ± 0.007 | | |
| `first sight, median`, degrees | 9.4 ± 2.1 | 9.2 ± 3.5 | 9.3 ± 2.7 | 5.6 ± 1.1 | 3.5 ± 0.6 | 3.6 ± 0.6 |
| `first sight, over 45 deg`, % | 18.0 ± 2.4 | 18.5 ± 5.2 | 19.2 ± 4.3 | 14.2 ± 2.9 | 9.7 ± 2.1 | 7.7 ± 1.9 |
| `likely places checked`, % | 63.9 ± 2.8 | 67.8 ± 2.2 | 69.2 ± 2.4 | 76.6 ± 2.5 | 75.2 ± 5.7 | 76.5 ± 3.6 |
| `likely place, off as it opens`, degrees | 24.3 ± 1.3 | 25.2 ± 1.2 | 25.9 ± 2.2 | 15.8 ± 0.5 | 17.9 ± 3.1 | 17.0 ± 3.8 |
| `backing into unchecked places`, % | 3.08 ± 0.23 | 3.36 ± 0.20 | 3.15 ± 0.15 | 2.42 ± 0.22 | 1.94 ± 0.38 | 1.44 ± 0.34 |
| `go-stop-go`, a minute | 35.9 ± 1.0 | 38.6 ± 1.4 | 33.8 ± 1.8 | 34.6 ± 1.3 | 32.0 ± 3.6 | 21.2 ± 2.6 |
| `view back and forth`, a minute | 11.7 ± 0.6 | 9.9 ± 0.8 | 9.4 ± 0.5 | 10.3 ± 1.0 | 9.6 ± 1.1 | 16.3 ± 3.3 |
| `standing, enemy in sight`, % | 36.8 ± 3.5 | 36.8 ± 4.3 | 39.1 ± 3.9 | 40.9 ± 4.2 | 29.9 ± 2.8 | 29.3 ± 2.5 |
| `standing, enemy just gone`, % | 29.0 ± 2.9 | 28.5 ± 3.2 | 28.3 ± 3.0 | 26.9 ± 3.2 | 19.6 ± 1.3 | 17.2 ± 2.2 |
| Spins a bot-hour | 0.73 ± 0.53 | 1.14 ± 0.74 | 0.08 ± 0.11 | 0.08 ± 0.11 | | |

- **The fit had bots stand less after a sight, as in the replay.** The policy before it stood 35.8 ± 3.8 % of the 5 s
  after one, in 12 games with the same settings. With an enemy in sight it was 41.1 ± 4.0 %, so that gain is within the
  spread.
- **Training with looks on made the policy stronger**: with looks on both sides it won 62.5 % of 285 rounds against its
  start. Forward and back are let go and pressed again about as often as by professionals. The detector tells it no less
  easily.
- **Standing with an enemy in sight got no better** by training or by sights. With sights bots do it a third
  more than people.
- **Replays of recorded play overstated what training does to the keys.** Forward still held 1.7 s after a turn rose
  from 56 to 62 % there, but in games only from 48.9 ± 2.1 to 50.8 ± 1.9 %, which is within the spread. People have 63.
- Looks lower what turning gives away and raise what everything does. With sights everything told bots 0.012 ± 0.011
  less than the same policy without; for the rest see [sights in games](#where-enemies-come-into-sight).
- Most spins were on de_nuke. The two sets with hardly any also had the new [view on ladders](#the-view-on-ladders), so
  this need not come from the training.

#### Keys in quiet

With no enemy in sight for 4 s before and after, bots with learned looks lost their run, from
over 200 to under 100 units a second within 0.6 s, 13.2 times a minute, professionals 5.3 and
public players 9.0 times. Most of the rise over older bots came with no key held, and two times
in three the bot ran again within 2 s. Measured in games, on recorded decisions and in a
simulation of whole rounds without enemies, with the library's own coordinator, looks, policy
and movement, which gives 13.7 for the same policy. There every gun has 20 rounds, more than some
hold; with their true clips the policy stops 13.0 times:

- **The table asked for it in part.** It knew for how long a key was held but not how fast
  the bot went. Points on open ground whose keys follow professionals' own chances brake 13.8
  times a minute if these are told by the version 5 cells and 9.9 times if the pace is known
  too. Drawing forward and side together or telling the way moved changes nothing more, and
  neither did fits to tables that also tell where the route lies or the room before the keys.
- **The pace alone cures the rolling out, not the braking.** Fitted over rounds of the
  simulation, the policy moves without a key 5.4 instead of 7.6 % of the time and brakes with
  no key held 3.3 instead of 5.0 times a minute, but in all still 13.4 times: a mean chance says
  how often to change keys, not when.
- **Rules and looks have a small part.** Without the rules that free a blocked bot the
  simulation gives 11.3, and bots stand a third longer. Without the looks it gives 13.2.
- **Walls.** Bots run into something 4.0 to 5.3 times a minute, people 1.7 times.

What does teach the policy when to hold on is play in which a run lost and taken up again
within 2 s costs, while the table with the pace holds how often keys change and fights stay
with the old policy. In 12 games of 20 minutes against 12 of the old policy, both with the newest
looks:

| | Old policy | Trained in quiet | Professionals | Public players |
|---|---|---|---|---|
| Stops from a run a minute | 12.6 ± 0.5 | 11.1 ± 0.4 | 5.3 ± 0.6 | 9.0 ± 1.0 |
| Moving with no key held | 6.6 ± 0.3 % | 4.8 ± 0.3 % | 4.5 ± 0.6 % | 4.2 ± 0.8 % |
| Forward let go and pressed again, or the reverse, a minute | 33.3 ± 1.3 | 30.2 ± 0.7 | 32.0 ± 3.6 | 21.2 ± 2.6 |
| Speeding up or braking | 50.8 ± 1.6 % | 46.9 ± 1.3 % | 40.9 ± 2.4 % | 43.1 ± 2.4 % |
| Way 45 to 135 degrees off the view | 37.2 ± 2.8 % | 34.2 ± 2.9 % | 29.1 ± 1.9 % | 30.2 ± 2.3 % |
| Told by movement, 0.5 is not at all | 0.674 ± 0.010 | 0.687 ± 0.009 | | |

Standing, first sights, hold-ups in doors and time stuck changed by less than their errors, and so
did what the detector tells by movement, though not for the better. The training is not a part of
the trainer yet, so further self-play may undo it.

#### Looks

`tools/botbrain_intent.py` learns from demos what the policy cannot hold on to, as it
draws every decision anew: a look that lasts. It needs `.bbtrain` files, and `.bbroll` files of
bots' games to learn where bots meet enemies. It plays no game; bots use its looks with
`bot_brain_looks`.

```sh
python3 tools/botbrain_intent.py train --output looks.bbintent --professionals train/ --public public/ --bots self-play/
python3 tools/botbrain_intent.py leaving --model old.bbintent --output left.bbintent --professionals train/ --public public/
python3 tools/botbrain_intent.py hand --model left.bbintent --output turned.bbintent train/
python3 tools/botbrain_intent.py sights --model turned.bbintent --output sighted.bbintent --maps cstrike/maps --people train/ public/ --bots self-play/ --checksums split.tsv
python3 tools/botbrain_intent.py chance --model sighted.bbintent --output looks.bbintent --professionals train/ --public public/ --bots self-play/
python3 tools/botbrain_intent.py evaluate --model looks.bbintent valid/
python3 tools/botbrain_intent.py replay --model looks.bbintent --policy bot.bbmodel --rein 0.3 0.1 -- valid/
python3 tools/botbrain_intent.py replay --model looks.bbintent --maps cstrike/maps self-play/
```

- A **look** is a view that stays within 5 degrees both ways for 0.12 s or more. Looks less
  than 5 degrees and 0.12 s apart are one. Time with an enemy in sight is left out.
- One network tells when a look is left (a chance a second, so that demos and bots, which
  decide at other intervals, agree), where the next one goes and how long the turn takes
  against the usual time for its angle. Where it goes is a mixture of 36 bins of 10 degrees
  around the view and of candidates: the threat places, remembered enemies, the way, the
  goal, the direction of movement, the two looks before and the nearest teammate.
- A second one tells where an enemy will come into sight within 3 s. It learns from the
  decisions before every first sight in demos and in bots' games, half of them turned as if
  the view had been elsewhere, and is not told of the looks before.
- Of 32 looks drawn from the first network, one is taken by the odds the second gives to an enemy
  within 5 degrees to either side of it, to the third power, [at any height](#the-height-of-looks). A look at a likely place is
  left later. If an enemy is likelier within 10 degrees of a threat place, a remembered enemy or
  the likeliest bin than of the view, the look is left sooner: at 12 times the difference a second.
- On maps that the file knows a third network says that instead of the second: see
  [Where enemies come into sight](#where-enemies-come-into-sight).
- The second also tells [how likely an enemy comes at all](#how-likely-an-enemy-comes-at-all). While hardly any
  does, as before a round, neither network has much say.
- The [hand](#the-hand) turns the view to a look and holds it there. `train` learns it from
  the same professionals (from public players if there are none); `hand` puts one into a file of looks learned
  before, whose networks stay as they are.
- After learning from people's own views, the looks steer the view along recorded ways, and
  the first network learns at the views it came to where the person looked (`--rounds`). There a look that is
  not the person's is left three times a second, and by that bots that stood left a look nearly twice as often as
  people do. So `train` ends with when looks are left once more, from people's own views alone; only
  the last weights for that change. `leaving` does the same to a file learned before. In recordings of
  professionals not learned from, looks of people who stand are left 0.46 times a second; the network said 0.81 before
  and 0.48 after. Replayed on self-play games rests over 2 s rose from 6.5 to 7.8 % of resting, with first sights no
  farther off.
- The **replay** turns the recorded features to each replayed view. Rays and drops are read
  between their neighbours, the rest is exact. It plays the threat, lost and spin rules, but
  cannot tell whether an enemy can have reached a place or a teammate covers it, and leaves
  out the corner rule.
- **`--rein`** is the factor on the odds of a turn that goes away from where the look ends,
  or toward it but more than 3 degrees past it, by the next decision. Each bin of the
  policy's turns counts by its slowest. A turn away is free as long as the view stays within
  4 degrees of the look. Holding still and turning toward it are always free.
- Two controls stand beside the learned looks, turning the view alone and with each rein. The
  **person's** own looks are about the most that any could give at first sight. **Random**
  ones are left by the first network alone and go to any of the 36 bins and the candidates
  alike: what a rein gives with them comes from holding a goal, not from choosing it.

**On bots' ways** (`.bbroll` files) a replay can be judged by first sights: a policy that turns
the view itself then has them as its games did (5.2 degrees against 5.3). A way begins 1.5 s after an
enemy was in sight, as looks do on a server.

**On people's ways** it cannot. The way in a replay is the recorded person's. People turn to an angle
as they step out to it: a second before an enemy came into sight they looked 17 to 20 degrees
from him, then 3. A replayed view cannot know of that step, so compare replays with each other
and not with people, and judge first sights on bots' ways or in games.

##### The first games and what was wrong

With `bot_brain_looks 2` and the first model the twitches were gone, but bots looked elsewhere more
often when an enemy came into sight. All of these figures are from recorded games:

| | Professionals | Public players | Without looks | First model, `2` | First model, `1` |
| --- | --- | --- | --- | --- | --- |
| Wide swings answered back, in 10 min | 19 | 36 | 47 | 10 | |
| Rests over 2 s, % of resting | 19 to 23 | 19 to 23 | | 32 | |
| First sight, median degrees | 2.6 | 3.2 | 5.1 | 7.8 | 5.1 |
| First sight over 45 degrees, % | 9 | 8 | 13 | 18 | 14 |

A replay of the last self-play games on de_dust2 and de_inferno shows the same: 5.4 degrees as
recorded and 7.9 with the first looks. Changing one thing at a time there, always with the first model,
moved the median by (spread over games):

| Change | Degrees |
| --- | --- |
| The best of the 8 looks drawn, known afterwards | -3.9 ± 0.6 |
| The best of 64 | -5.4 ± 0.7 |
| The second network to the third power, 32 draws | -1.1 ± 0.2 |
| No second network | +3.0 ± 0.5 |
| Turns that take no time | -1.1 ± 0.3 |
| Hitting the chosen place exactly | -0.8 ± 0.2 |
| Looks left twice as often | -0.3 ± 0.3 |
| Following places by up to 8 degrees a decision | -0.3 ± 0.2 |

These overlap and do not add up. **The choice among good looks was the main fault**, not a lack of
them: the best candidate lay 1 to 2 degrees from where the enemy came into sight. The second network
had learned only from people, who know of an enemy before a fifth to a quarter of their first sights;
bots do before 70 %, from memory and calls.

What was changed, and the median on half of these games, on which it was chosen: the second network
learns from all views and from bots' games (7.3 to 6.8 degrees), counts more and hits better (5.5),
within 5 degrees instead of 10 (5.1), draws looks to likelier places (4.8), looks count from 0.12 s
(about 0.6 nearer), and heights count (0.2 nearer, and 1.9 instead of 2.7 degrees off in height).

The server's own code on recordings of the last self-play iteration, which was not learned from. How looks are
drawn was chosen on its de_dust2 games alone; all its games helped to choose the recordings that the second network
learns from. The last row is of an earlier self-play run that served for no choice at all, replayed by other code
with the server's looks. Spread over games, 3 seeds:

| First sight, median degrees (over 45 degrees, %) | Recorded, no looks | First looks | Looks now | Now against recorded |
| --- | --- | --- | --- | --- |
| de_inferno | 5.6 (13.7) | 8.9 (18.7) | 5.5 (13.9) | -0.1 ± 0.5 (+0.2 ± 0.7) |
| de_dust2 and de_inferno, all | 5.4 (12.6) | 8.0 (17.2) | 4.6 (12.5) | -0.8 ± 0.3 (-0.1 ± 0.7) |
| de_nuke, de_train, de_tuscan, de_cpl_mill | 13.0 (23.1) | 18.9 (28.3) | 12.7 (23.9) | -0.3 ± 0.7 (+0.8 ± 0.7) |
| de_dust2 and de_inferno, earlier run | 4.5 (13.2) | 6.9 (16.5) | 4.0 (12.5) | -0.5 ± 0.2 |

- **First sights are at least as near as without looks**, and 3.3 to 6.2 degrees nearer than with the first looks
  (± 0.4 to 1.3). They are still farther off than people's.
- Wide swings answered back rise from 2 or 3 in 10 min of the time that looks steer to between 14 and
  16. The policy's own right after an enemy come on top, so expect about 19 in games. Rests over 2 s
  fall from 28 to 30 % of resting to 20 to 23 %.
- Twitch bursts stay rare, 0.1 to 0.2 in 10 min against 1.6 as recorded. Both styles do alike.
- Counted as swings back within 1 s, the looks now have 10.1 ± 0.4 a minute, about as many as
  recorded (9.0 ± 0.2) and more than people (7 to 7.3); the first had 5.2 ± 0.2.
- On held-out people's ways the looks now are 5.0 ± 0.6 (professionals) and 4.5 ± 1.0 degrees
  (public players) nearer than the first.
- In the tool's own replay of these games a policy with rein 0.3 (`1`) has a median of 6.0 ± 0.5
  with the looks now, 7.1 ± 0.4 with the first and 6.3 ± 0.3 with its rules and no looks.

Self-play bots have no reaction time, so they remember enemies that a bot of a playable difficulty would not have
noticed. Without those the replay's medians change by less than 0.1 degrees.

In 12 games of 20 minutes on four maps, against 12 of the same policy without looks (spread twice the
standard error; the bots with looks also planned grenades ahead):

| | Without looks | Looks now | Professionals |
| --- | --- | --- | --- |
| First sight on de_dust2 and de_inferno, median degrees | 5.2 ± 0.7 | 4.3 ± 0.5 | 3.2 ± 0.6 |
| First sight on all four, median degrees | 9.5 ± 2.8 | 6.9 ± 1.8 | 3.5 ± 0.6 |
| Likely places checked on three maps and de_train, % | 61.3 ± 1.4 | 70.6 ± 2.0 | 75.2 ± 5.7 (without de_train) |
| View back and forth a minute | 12.6 ± 1.0 | 10.4 ± 1.0 | 9.6 ± 1.1 |
| Moving backwards, % | 9.2 ± 0.4 | 10.8 ± 0.7 | 8.1 ± 1.3 |
| Rounds out of time, % | 2.8 ± 3.4 | 8.9 ± 3.3 | |
| Told from people by turning (0.5: not at all) | 0.793 ± 0.004 | 0.866 ± 0.010 | |
| Told from people by movement | 0.698 ± 0.007 | 0.701 ± 0.013 | |

**So the looks point better and are calmer, but the way the view turns gives bots away more.** The turns were
smooth curves, all of one shape, and the rests stood still to the hundredth of a degree. The hand is the answer
to that. Its [first games](#the-first-games-with-the-hand) showed bots that spin, which the one after it
cured. The shipped file has that one, sights, the chance of an enemy and looks of any height.

##### Where enemies come into sight

Where an enemy will come into sight depends on the map and on the next step, and the features tell a network little of
either. `botbrain_intent.py sights` (`tools/botbrain_sights.py`) learns both for the maps in a folder and puts them,
with a third network, into a file of looks learned before, whose networks stay as they are. On those maps
(`src/botbrain/sights.cpp`) a bot is told, by directions of 5 degrees around it,

- how often an enemy came into sight there from about where it is, in people's games and in bots': counts of cells of
  96 units, 80 high, with half and less of those beside, above and below;
- where the up to 256 points are, a team, at which enemies stood most often as they came into sight: those in sight now,
  those that 0.2 s more of its own movement will bring into sight, and those that 0.5 s will. A wall in its way halves
  the step.

**That is what someone knows who has played the map often.** It comes from recordings alone and says nothing of where
any enemy is now; the bot's memory and calls stay what they were.

The network learns from the decisions within 3 s before every first sight, most of them from the last 0.8 s, and half of
them turned as if the view had been elsewhere. A recording is told only what the others know: the counts leave out the
sixth of the recordings that it is in. Bots' games count twice as much as people's, as they are few.

Looks go by it like this (`SightUse`; the file holds these settings):

- half of the draws of the next look go where it expects an enemy, at the height at which enemies stand there, and half
  where people would look as before. Of 64 draws one is taken by the odds of an enemy within 5 degrees, to the fifth
  power. The height is that of the chest: at heads bots looked higher than people do;
- a look is left for a better place at up to 48 times the difference a second, and that pull sets in over the first
  0.8 s of a look (`patience`). Without this the view went back and forth between places that are about as likely, 20
  times a minute where the looks before did 11 times;
- a place counts for less the longer the turn there, by e in 140 degrees (`reach`). Without this bots made a fifth to
  two fifths more turns of over 60 degrees than with the looks before, and turning gave them away by 0.02 more, with
  first sights no nearer.

Where the file also tells [how likely an enemy comes at all](#how-likely-an-enemy-comes-at-all), that weighs the first
two: the part of the draws and the pull.

What a place lets see is found by rays through the map and remembered. A look with sights takes about 65 microseconds of
a decision in place of 27, most of it the network: for 10 bots about 1.2 % of one core more. That holds once the places
of a map are remembered. **In the first game on a map** every new place of an eye costs up to 768 rays: asking what it
sees then took 50 to 75 microseconds on average, 250 to 365 at the 99th percentile and 0.6 to 2.0 ms at most, and 7 to 8
on average when the same game was played again.

`sights` needs the `.bsp` files and takes the map of a self-play recording from its name. **It learns only from
recordings of the version of a map that is in the folder**, since places are told as shares of the map's size and those
of another version land elsewhere. `--checksums` names tables that tell the version of a recording by its name, such as
the `split.tsv` of a library. Of recordings in none of them the walls tell: nine in ten of the 16 rays round the eyes in
the features must end where the map has a wall. Of 2,135 recordings with the map's own checksum the least had 96 % of
its rays right, and of 222 of other versions the most had 65 %. Only nine more, of a de_cbble with nearly the same
walls, had 97 to 99 %, so give checksums where there are some. The log says for each map how many were left out and why.

A map with fewer than 800 first sights (`--least-sights`) is left out of the file: told of a known map from only 400,
the network expected the next enemy no better on de_train than without a map. `replay` goes by sights only with
`--maps`, and leaves out recordings on other maps and of other versions, by their walls. A file knows the first sights
of the recordings that it was learned from, so judge on others.

The file learned last (4 minutes on two threads) knows seven maps, from 128,000 first sights: de_cbble, de_cpl_mill,
de_dust2, de_inferno, de_nuke, de_train and de_tuscan. Left out as other versions were 53 of 64 recordings of de_aztec,
43 of 86 of de_cbble, 45 of 590 of de_inferno and 90 of 600 of de_nuke. That left de_aztec 743 first sights; de_prodigy
has 612 and de_dust 434. Bots look on those three as without sights. For de_prodigy that may be too careful: on 6
recordings kept back its 612 did help.

On a map that the file does not know bots look as they did before, to the last bit. The map is told by its checksum, so
another version of it is unknown too.

The first file with sights, which had learned from the other versions as well: the server's own code on self-play
recordings that nothing was learned from and that served for no choice but the last one named below, the last games of
two runs (24 games on six maps each, 41 hours of bots with two seeds and 20 as recorded):

| | Recorded, no looks | Looks before | Looks with sights |
| --- | --- | --- | --- |
| First sight on de_dust2 and de_inferno, to the side, median degrees | 4.5, 5.4 | 4.6, 5.4 | 3.9, 4.2 |
| The same with height | 5.4, 6.5 | 6.1, 7.1 | 5.4, 5.7 |
| First sight on the four other maps, to the side, median degrees | 16.9, 13.0 | 15.7, 13.2 | 11.2, 8.5 |
| The same with height | 18.1, 14.1 | 17.3, 14.6 | 12.6, 10.0 |
| First sight over 45 degrees, % | 18.2, 17.2 | 18.2, 18.0 | 15.0, 13.7 |
| Likely places looked at within 1.5 s, also behind walls, % | 60.7, 57.8 | 71.5, 67.2 | 69.0, 65.9 |
| Likely places checked as they open, as the scorecard counts, % | | 68.6, 66.2 | 73.8, 73.8 |
| Rests over 2 s, % of resting | 14.8, 15.5 | 8.5, 9.0 | 8.8, 10.0 |
| View back and forth a minute | 15.8, 18.1 | 14.9, 10.4 | 15.3, 11.3 |
| Turns of over 60 degrees a minute | 9.2, 6.5 | 13.0, 9.0 | 13.9, 10.0 |
| Full turns within 1 s off ladders, an hour | 0.05, 0.15 | 0.17, 0.22 | 0.07, 0.15 |
| Sweeps of 270 degrees or more one way, an hour | 1.6, 1.0 | 3.1, 1.1 | 2.7, 0.9 |
| Told from people by turning | 0.775, 0.755 | 0.725, 0.699 | 0.728, 0.700 |
| Told from people by turning and the way walked | 0.781, 0.759 | 0.840, 0.811 | 0.846, 0.813 |

- **First sights are nearer on every map**: to the side by 0.7 ± 0.2 and 1.2 ± 0.3 degrees on de_dust2 and de_inferno
  and by 4.5 ± 0.9 and 4.7 ± 1.2 on the others, which is 29 and 36 % less. People have about 3 on the
  first two.
- **Likely places are checked more as they come into the open**: by 5.3 ± 2.1 and 7.6 ± 2.0 points by the rule of
  `likely places checked` in the [scorecard](#telling-bots-from-people), over all games of a run together, one seed.
  The row above it is a stand-in from the features alone: whether the view comes within 10 degrees of the likeliest
  place within 1.5 s. It also counts places that are still behind walls, and those are looked at a little less, by
  2.4 ± 0.5 and 1.1 ± 1.0 points. A first version without `reach` had 70.2 and 67.4 % there, but turned more.
- Rests, spins and sweeps are no worse than with the looks before. The view goes back and forth 0.4 to 0.9 times a
  minute more, which is little but not nothing.
- The detector tells turning no more easily than with the looks before, by 0.003 ± 0.004 and 0.001 ± 0.006 (12 games of
  each run on de_dust2, de_inferno and de_nuke), nor turning with the way walked, by 0.006 ± 0.004 and 0.002 ± 0.005.
- The settings were chosen on another run's games, on de_dust2, de_inferno, de_nuke and de_train. The reach was added
  after a first version, without it, had been judged on the two runs of the table: it had turning give bots away by 0.02
  more there, and only that was taken from them.
- The file learned last is judged in the next table.
- A replay keeps the recorded way: it cannot tell what a nearer crosshair wins or how bots' keys fit the view.

The file learned last, from recordings of the right versions only, on the 24 games of iteration 19 of a third run, whose
iteration 18 it learned from (six maps, 59 hours with three seeds and 20 as recorded, when the looks before reined the
policy in). The spread of the change is over games. Rests and the ways there and back are counted by other code than in
the first table, so compare them only within this one:

| | Recorded | Looks before | First file | Last file | Last against before |
| --- | --- | --- | --- | --- | --- |
| First sight on de_dust2 and de_inferno, to the side, median degrees | 5.4 | 5.0 | 4.0 | 4.0 | -1.0 ± 0.2 |
| First sight on the four other maps, to the side, median degrees | 12.7 | 12.4 | 7.7 | 8.0 | -4.4 ± 0.9 |
| First sight over 45 degrees, % | 17.7 | 17.1 | 12.8 | 13.2 | -3.9 ± 0.7 |
| Likely places checked as they open, as the scorecard counts, % | 70.1 | 69.1 | 77.5 | 78.8 | +9.7 ± 1.6 |
| Likely places looked at within 1.5 s, also behind walls, % | 64.0 | 63.8 | 62.2 | 61.8 | -2.0 ± 0.9 |
| Time in rests over 2 s, % of resting | 28.4 | 30.9 | 32.9 | 32.0 | +1.1 ± 0.6 |
| View there and back by over 15 degrees, a minute | 9.9 | 8.5 | 9.8 | 10.4 | +1.9 ± 0.5 |
| Turns of over 60 degrees a minute | 10.1 | 7.8 | 9.1 | 9.5 | +1.8 ± 0.4 |
| Full turns within 2 s off ladders, standing, an hour | 0.26 | 0.24 | 0.44 | 0.65 | +0.41 ± 0.13 |
| Full turns within 2 s off ladders, moving, an hour | 0.51 | 0.22 | 0.34 | 0.34 | +0.12 ± 0.12 |
| Told from people by turning | 0.707 | 0.736 | 0.735 | 0.735 | -0.001 ± 0.004 |

- **What sights gain is there on each of the six maps**, from 0.8 ± 0.2 degrees on de_dust2 to 9.1 ± 1.1 on de_cpl_mill.
- **Against the first file little changes**, as at most 15 % of the recordings of these maps were of other versions.
  De_train is 0.6 ± 0.2 degrees farther and de_dust2 0.3 ± 0.1 nearer. A file learned the same way but with the three
  small maps in it was 0.3 ± 0.4 degrees nearer than the first on de_train, so much of that is chance in learning.
- **Bots turn all the way round within 2 s more often while they stand**, 38 times in 59 hours rather than 14. By turns
  within 1 s, which the first table counts, there are next to none. People on their own ways do it 0.28 times an hour,
  moving or not. A second replay by other code did not show it: 0.09 ± 0.09 an hour more. The view also goes there and
  back more. The detector does not notice either.

**In games** the last file did what the replays promised. Two sets of 12 games with the same policy differ in the file of
looks, and stand with all their rows [under the keys](#results-in-games):

- The crosshair was 3.7 ± 2.9 degrees nearer at first sight in the median, most of the way to people's. The share
  of sights over 45 degrees off came about half the way.
- Likely places were checked as often as by people, and as one opened the crosshair was as near to it as theirs, 10
  degrees nearer than before. Bots backed into unchecked places less, but still more than people.
- The view went back and forth 0.9 ± 1.1 times a minute more, which is within the spread, and spins stayed as rare. The
  full turns within 2 s were not counted there.

##### Walls next to a bot

With `bot_brain_wall_looks 1` a bot that stands looks past the walls next to it. In cover bots faced something
within 150 units 35 % of the time that they stood, people 10 to 13 %: people less often look at a wall as they stop, and
those who do turn away twice as soon. In simulated games held looks turned the bots' view 96 % of the time that they
faced a wall, and 92 % of those looks ended at it. The looks changed often enough, 0.7 times a second, but 81 % of the
next ones went to a wall again: the sights go by cells of the map, so a place where enemies often come into sight counts
in full also where a wall hides it from these eyes.

So the chance of an enemy counts only 3 % in a direction with something solid within 150 units before the eyes
(`WallShare` in `src/botbrain/intent.cpp`): where the view is, at the best other place, and for each look drawn. This
holds only

- while the bot is slower than 20 units a second;
- while it knows of no enemy, from 10 s into a round on, and not when the age of the round is not known;
- off ladders and without a grenade in hand.

The 3 % come from people. In 198 HLTV recordings those who stand with no enemy about turn from a wall to a free
side 0.48 times a second. Bots did so 0.23 times, with a share of 50 % 0.29, with 10 % 0.40 and with 3 % 0.49 times.
With `bot_brain_wall_looks 0` a bot sends the same commands as before, to the last bit.

On a map whose sights the looks do not know, the network that knows no map says where enemies come into sight, and the
same share counts there. In 36 simulated games of 6 minutes on the same three maps, without their sights, stretches in
the open or facing something within 150 units went from 27.1 to 20.8 % (−6.2 ± 3.0), and turns of 90 degrees or more
within 1 s from 1.7 to 2.3 a minute of standing (+0.6 ± 0.2).

In 54 simulated games of 6 minutes on de_dust2, de_inferno and de_nuke, against the same games without it, none of
which the share was fitted to:

| | Without | With |
| --- | --- | --- |
| 20 s stretches with 2 s or more of standing in the open or facing something within 150 units | 23.3 % | 18.5 % (−4.8 ± 1.9) |
| The same in cover, facing something within 150 units | 12.2 % | 7.1 % (−5.0 ± 1.5) |
| The same in the open | 11.9 % | 11.7 % (−0.3 ± 1.5) |
| Standing, of the time with no enemy about | 15.7 % | 16.0 % (+0.3 ± 1.0) |
| Looking at a wall within 150 units for 1.5 s or more, of the time with no enemy about | 12.7 % | 11.2 % (−1.5 ± 0.7) |
| Turns of 90 degrees or more within 1 s, a minute of standing | 1.3 | 1.6 (+0.3 ± 0.3) |
| Walks to and fro, of stretches of 10 s with no enemy about | 6.2 % | 7.3 % (+1.0 ± 0.4) |

The last two rows are the price. In the 54 games that the share was fitted to, walks to and fro went down by
0.4 ± 0.8, and over all 108 they changed by +0.3 ± 0.5. Hits, kills, planted bombs and blocked bots did not change by
more than the error; the detector knew the bots by 0.0025 ± 0.0016 more. A door counts as closed.

In 18 games of 20 minutes on a server with it and 18 without, on the same maps:

| | Without | With | Professionals |
| --- | --- | --- | --- |
| 20 s stretches with 2 s or more of standing in the open or facing something within 150 units | 21.9 ± 1.9 % | 17.7 ± 2.0 % | about 14 % |
| Looking at a wall within 150 units for 1.5 s or more, of the time with no enemy about | 12.3 ± 0.8 % | 10.5 ± 0.7 % | 7.4 % |
| Standing in cover, facing something within 150 units, of that time | 35 % | 25 % | 17 % |
| The same, 150 to 600 units | 37 % | 44 % | 24 % |
| The same, more than 600 units | 28 % | 32 % | 59 % |

Nothing else got worse by more than the error. But most looks that left a near wall went to one further off: with a
limit of 600 units in place of 150 the first row does not change.

##### How likely an enemy comes at all

The network of enemies and the one of sights learned from the last 3 s before first sights alone. So they always name a
place, also before a round, when no enemy can come, and the pull of that place had bots search the map with their eyes
while they waited: with the looks before sights the view turned back 120 times in 10 minutes there on de_dust2 and
de_inferno, where professionals do it 28 times and public players 73. The network of looks alone, which saw many waits,
was calm.

The network of enemies has one output that said nothing. It now tells the chance that an enemy comes into sight at all
within 3 s, learned from decisions with no enemy in sight of professionals, public players and bots alike, the time
before a round among them: 0.0001 to 0.0003 there in the median, and 0.04 to 0.07 in a round. **Below a chance of 1 %
(`sure` in the file) all that says where an enemy comes counts less, in proportion**: the pull of both networks, their
odds in the choice among draws, how much later a look at a likely place is left, and with sights the part of the draws
that go where an enemy is expected. What people look at stays, so the view does not freeze.

`train` learns this by itself; `chance` gives it to a file learned before (about a minute), with or without sights, and
changes nothing else in it. Without sights that network is asked anyway. With them it is one network more: 51 to 52
microseconds of a decision in place of 42 in the replay, which is 0.3 % of one core for 10 bots.

The server's own code on the 24 games of the last table (59 hours with three new seeds, so the columns that are in both
tables differ a little), and what the chance adds to sights. "Waits" are those before a round, their first 10 s:

| | Recorded | Looks before | Sights | Sights and chance | What the chance adds |
| --- | --- | --- | --- | --- | --- |
| View turned back in waits, in 10 min, de_dust2 and de_inferno | 119 | 120 | 42 | 45 | +2 ± 3 |
| Looks left in waits, a second | 0.71 | 0.72 | 0.61 | 0.51 | -0.11 ± 0.02 |
| View still in waits, % of the time | 54 | 54 | 58 | 64 | +6.0 ± 0.8 |
| Rests over 2 s in waits, % of resting | 9 | 10 | 8 | 14 | +6.6 ± 1.0 |
| First sight on de_dust2 and de_inferno, to the side, median degrees | 5.4 | 5.1 | 4.0 | 4.1 | +0.09 ± 0.07 |
| First sight on the four other maps, to the side, median degrees | 12.7 | 12.7 | 8.1 | 8.3 | +0.2 ± 0.2 |
| First sight over 45 degrees, % | 17.7 | 17.1 | 12.7 | 12.7 | -0.1 ± 0.2 |
| Likely places checked as they open, as the scorecard counts, % | 70.1 | 68.8 | 79.1 | 78.7 | -0.5 ± 1.0 |
| View there and back by over 15 degrees, a minute | 9.9 | 8.5 | 10.3 | 9.7 | -0.6 ± 0.2 |
| Time in rests over 2 s, % of resting | 28.4 | 31.2 | 32.3 | 32.4 | +0.1 ± 0.3 |
| Full turns within 2 s off ladders, standing, an hour | 0.26 | 0.17 | 0.79 | 0.99 | +0.20 ± 0.12 |
| of them before a round, a count | 1 | 1 | 0 | 11 | +11 ± 3 |
| Full turns within 2 s off ladders, moving, an hour | 0.51 | 0.27 | 0.43 | 0.53 | +0.10 ± 0.11 |
| Told from people by turning | 0.707 | 0.736 | 0.735 | 0.731 | -0.004 ± 0.004 |
| Told from people by turning and the way walked | 0.756 | 0.796 | 0.796 | 0.792 | -0.004 ± 0.003 |

Longer waits too, turned back in 10 minutes on de_dust2 and de_inferno, in the tool's own replay (up to 500 waits of
each, their first 10 s, three seeds, from recordings that neither the sights nor the chance were learned from):

| Waits of | Recorded | Looks before | Sights | Sights and chance |
| --- | --- | --- | --- | --- |
| Bots with looks | 100 ± 13 | 111 ± 8 | 51 ± 5 | 53 ± 8 |
| Bots without looks | 55 ± 4 | 107 ± 9 | 46 ± 4 | 45 ± 3 |
| Professionals | 22 ± 4 | 106 ± 16 | 126 ± 13 | 42 ± 5 |

A second replay, written apart from the tool's, of professionals' waits in 60 other recordings that nothing was learned
from agrees. On de_dust2 and de_inferno the view turned back in 10 minutes 29 ± 4 times as recorded, 114 with the looks
before, 117 with sights and 47 with sights and the chance.

- **Sights alone calm short waits**, perhaps as their pull sets in slowly (`patience`): bots' waits in self-play last
  3 s. In the waits of professionals, 10 s in the median, the view with sights turned back no less than before, and
  there the chance is what helps. It is also all there is on maps that the file does not know: 34 ± 5 instead of 75 ±
  18 in professionals' waits on such maps.
- **In rounds it changes little**, though the chance is below 1 % at a quarter of the decisions there with no enemy in
  sight, which count 0.82 on average. First sights are 0.1 to 0.2 degrees farther off, near the spread. On de_nuke it
  was 1.1 ± 0.4, but 0.2 ± 0.5 with other seeds on the same games, so whether anything is lost there is uncertain.
- **It does not take back the full turns that sights brought, it adds some.** In rounds, standing, there are 47 in 59
  hours with it and 46 without. Before a round there are 11 rather than none, nearly all of them three looks the same
  way, most by more than 130 degrees, begun within 2 s of the start. That is 2.6 an hour of waiting, not above people's:
  professionals make between about 1 and 4 there, as counts on different recordings gave 1.1 ± 0.6 and 4.1 ± 1.5, each
  from few turns, and public players 2.4 ± 1.9. The chance does this without sights too: given to the looks before, it
  raised full turns from 0.17 to 0.53 an hour standing and from 0.27 to 0.72 moving.
- The hand still rests too little: people rest over 2 s for 57 to 61 % of their resting in waits. It learned nothing
  from the time before the first step. Taught from that too, it came to 28 % instead of 14, but the view turned back a
  little more, by 4 ± 1 in 10 minutes on all maps, and full turns became no fewer. So it stays as it is.
- **Games agree, for short waits.** Four games of 20 minutes each on de_dust2 and de_inferno, with waits of 3 s before
  every round: the view turned back 43 times in 10 minutes of waiting with sights alone (36 and 50 in the two halves)
  and 38 with the chance and any height of looks (34 and 42). Self-play with the looks before sights had 110 to 130,
  professionals have 28 and public players 68. Rests over 2 s were 26 to 34 % of the resting instead of 13 to 21, and
  there were 2 full turns in 38 minutes instead of none. Longer waits have only been replayed.

##### The height of looks

Drawn once, looks go down as often as people's: 15 % of them by more than 10 degrees, people's 17 %. The choice among 32
draws threw them away: the odds of a draw also counted how near it is to an enemy's likely height, 10 degrees up and
down, to the third power. That left 4 %, and bots looked level over floors and stairs. So height does not count in that
choice any more (`near_pitch` in the file is 1000 degrees). Half of the draws still go where sights expect an enemy, at
the height at which enemies stand there.

Two sets of 12 games with the same policy, sights and chance, that differ in this number alone:

| With no enemy in sight, % of the time | 10 degrees up and down | Any height | Professionals | Public players |
| --- | --- | --- | --- | --- |
| View over 20 degrees down | 0.9 ± 0.4 | 2.8 ± 0.6 | 5.0 ± 1.4 | 5.7 ± 2.0 |
| 10 to 20 degrees down | 3.6 ± 0.8 | 6.9 ± 1.4 | 10.6 ± 2.0 | 12.2 ± 2.5 |
| Within 5 degrees of level | 73.9 ± 1.8 | 66.5 ± 3.2 | 60.3 ± 3.8 | 59.0 ± 4.4 |
| Over 15 degrees up | 1.3 ± 0.3 | 2.5 ± 0.5 | 2.0 ± 0.5 | 1.3 ± 0.4 |

- Nothing was lost that the games can show: first sights 6.0 ± 1.4 and 6.2 ± 1.6 degrees, likely places checked 76.5
  and 76.2 %, the first shot as soon and as near. A replay had them 1.0 degree farther off with height.
- Turning told bots by 0.729 ± 0.006 instead of 0.737 ± 0.007, within the spread. **Everything told them as surely as
  before**, 0.838 against 0.836, though it had been hoped to fall by 0.01 to 0.03.

##### The hand

Two small networks (`tools/botbrain_hand.py`, `src/botbrain/hand.cpp`) give the next yaw rate and, knowing it, the
next pitch rate, 32 times a second, as one of the policy's 37 bins and a rate within it. They are told

- the way left to the look's end, the time left for the turn, its size and how long ago the look before was left;
- the last four rates, how long the view has rested, and how much it turned over the last 1, 4 and 16 s;
- the bot's speed and direction of movement.

They learned the steps of 330 recordings of professionals, half of them mirrored, by the odds of the step that
came next: 2.0 million steps in 80 s on two threads. Nothing is added to what they draw, and they never learned
from bots or the detector. A step is a decision of a bot, 1/32 s; the demos' own, of 43 ms, are cut anew.

A hand that is told exactly where and when a look ends does not turn as people do. In a recording the end is
known only afterwards, as the middle of where the view then stayed, so every rest seemed a miss that people put up
with and a small correction seemed never to be made. On people's own looks that hand had three times their twitch
bursts. So while learning

- the end told misses that middle by 1 degree (standard deviation), once a look; the time told is off by 15 %;
- a look is told of up to 0.1 s before the view set out, as nobody answers at once;
- a way that leaves the direct one by over 5 degrees and a tenth of the turn is left out: that is a swing out and
  back, not a turn to the look. Looks have such swings of their own;
- steps faster than 50 degrees a second away from an end more than 8 degrees off are left out too. People stop and
  swing back within a turn or drift on before they set out, and a hand that learned it went on away from a look's end
  ever faster;
- how people brake is learned a second time, told of an end that they have passed already by 4 to 180 degrees. People
  stop in time, so nothing else says what to do past an end at speed. These are the 0.3 million steps near the end of a
  turn in which its speed falls by 30 % or more, 164 beside every 1024 others.

The last two came after the [first games](#the-first-games-with-the-hand), so did the side round which the hand is told
the way. It stays the one on which the look began, also when the view is over half a turn past the end. Told of the
shorter way a view that far on was sent on all the way round. Beyond 270 degrees it is the shorter way again.

How large these are was not measured in people but chosen, by the bursts and rests of a hand on professionals' own
looks and by the detector, on recordings and games that the tables below leave out. With a miss of 0.25 or 0.5 degrees
the detector told bots by turning 0.01 to 0.02 more easily and first sights came no nearer.

On a server the hand draws one decision ahead. Over a decision the view turns by exactly the rate drawn, and its
speed goes without a jump to one that suits the next decision too (`TurnGlide::Follow`): zero if that rests or turns
the other way, else the harmonic mean of the two. People's own motion sent through this and compared with itself by
the detector scored 0.546 (0.5: cannot be told), through the policy's glide 0.574. Below 30 frames a second decisions
come late and the view turns on at that last speed. A hand about to rest then stops short of where it reckoned
to be and has to go on: a made-up one stopped on the way in each of 20 turns at 10 commands a second, in 7 of 20 at
25, and in none at 30 or at 100.

Recorded games of 20 minutes, two with looks and two without on each of de_dust2, de_inferno and de_nuke, that served
for no choice. For the last column the view of the games with looks was replaced where looks steer it; the detector
learned anew each time. Spread is the standard error over games:

| Told from people by (0.5: not at all) | Without looks | Looks, no hand | Looks and hand |
| --- | --- | --- | --- |
| Turning | 0.794 ± 0.027 | 0.873 ± 0.008 | 0.740 ± 0.013 |
| Movement | 0.697 ± 0.005 | 0.702 ± 0.009 | 0.705 ± 0.009 |
| Everything | 0.829 ± 0.006 | 0.877 ± 0.006 | 0.847 ± 0.006 |

The server's own code on self-play recordings that served for no choice of the hand (17 games, 8 of them on de_dust2
and de_inferno, 3 seeds; turning, rests, bursts and places on two games of each of those three maps, 2 seeds;
reversals on the same with one seed):

| | Recorded, no looks | Looks, no hand | Looks and hand | Professionals |
| --- | --- | --- | --- | --- |
| Told from people by turning | 0.743 | 0.856 | 0.741 | |
| First sight on de_dust2 and de_inferno, to the side, median degrees | 6.2 | 4.8 | 5.6 | |
| The same with height | 7.4 | 5.7 | 7.3 | |
| First sight on the four other maps, to the side, median degrees | 12.7 | 11.1 | 11.8 | |
| The same with height | 13.6 | 11.8 | 13.0 | |
| First sight over 45 degrees, %, on those two and on the other four maps | 14.5, 22.8 | 12.0, 23.3 | 12.9, 23.1 | |
| Likely places looked at within 1.5 s, % | 57.8 | 68.8 | 68.3 | |
| Wide swings answered back, in 10 min | 48.5 | 26.6 | 27.7 | 19 |
| Twitch bursts moving and standing, in 10 min | 4.5, 2.9 | 1.2, 0.4 | 1.2, 0.5 | 2.9, 0.6 |
| Rests over 2 s, % of resting | 14 | 22 | 6 | 24 |
| Yaw turned back twice within 0.14 s, a minute | 3.9 | 1.9 | 5.2 | 5.0 |
| Pitch turned back twice within 0.14 s, a minute | 14.4 | 0.2 | 6.3 | 5.6 |

- **Turning gives bots away no more than without looks**, in both. Everything together still does by 0.02.
- **On de_dust2 and de_inferno most of what looks gained at first sight is gone.** The hand is 0.8 ± 0.1 degrees farther
  off to the side than looks without a hand, and 1.6 ± 0.2 with height. Against no looks that leaves 0.5 ± 0.6
  and 0.1 ± 0.5 nearer, which is no measurable gain. A second replay by other code, of 12 games there from each of two
  self-play runs, had the hand 0.1 ± 0.2 and 0.2 ± 0.3 nearer than no looks to the side but 0.6 ± 0.2 and 0.5 ± 0.3
  **farther off** with height. In games looks without a hand had 4.3 there and no looks 5.2, so expect about 4.7.
- **On the four other maps** it is 0.9 ± 0.9 nearer than without looks to the side and 0.6 ± 0.8 with height, which
  is within the spread too.
- A hand settles as late and as near to its goal as people's. A part of the height was that the choice of
  a look then counted enemies within 10 degrees up and down of it, before that 5: with 5 first sights on de_dust2 and de_inferno came 0.3 to 0.5 degrees nearer with height, no
  nearer to the side, and turning gave bots away 0.02 more.
- **Rests over 2 s are too few, and fewer than without looks**: 6 % of resting against 14 %, and in the six games
  above 13 % against 16 % without looks and 25 % with looks and no hand. The view starts to move again too often, which
  may look restless. On people's own looks the hand rests that long for 23 % of resting, as they do (24 %). Bots'
  looks are shorter than people's, and a hand that just arrived moves again sooner than one that has long rested.
- Wide swings are counted as in the table of the first games: swings of 10 degrees or more, two or more in a row each
  answering the last within a second. That is from the second replay; public players have 36. In its other run, which
  served for no choice, it had 40 without looks, 40 with looks and 41 with the hand: neither lowers them there.
- **The hand makes small quick corrections**, of 0.3 degrees or more in the last two rows. In the 43 ms steps of
  recordings they are as many as professionals'. Looks without a hand had almost none in height.
- **At 100 frames a second a spectator sees more of them than without looks.** While looks steer, the yaw turned back
  twice within 0.1 s, by 0.3 degrees or more, 2.4 times a minute, against 1.2 without looks and 0.6 with looks and no
  hand (4 games; by a degree or more 0.5, 0.3 and 0.1), and about alike at 30, 60 and 250. Over all the time of the 17
  games it was 3.9, 2.9 and 1.8. No recording of people is fine enough to say how many they have. The count of twitch
  bursts does not see them, so look for them first when watching games, at rest and just after a turn.

The tables above are of the hand before the last two lessons.

##### The first games with the hand

Twelve games on each of two sides, with looks and the hand and without looks, the same policy, on de_dust2,
de_inferno, de_nuke and de_train. That hand had not learned to brake:

| | Without looks | Looks and hand |
| --- | --- | --- |
| Told from people by turning | 0.798 | 0.756 |
| Told from people by movement | 0.676 | 0.685 |
| Told from people by everything | 0.821 ± 0.004 | 0.861 ± 0.009 |
| First sight on de_dust2 and de_inferno, median degrees | 5.9 | 4.7 |
| Likely places checked, % | 64 | 71 |
| View back and forth a minute | 11.4 | 10.4 |
| Spins an hour of a bot | 1.00 ± 0.25 | 4.09 ± 0.73 |

**The spins were the hand's.** A spin is 360 degrees one way within a second. Off ladders there were 0.04 an hour
without looks and 3.1 with the hand; on ladders about 1 an hour in both, which was
[the route's fault](#the-view-on-ladders). Running on 15 to 30 degrees past an end at 600 to 1000 degrees a second,
that hand went on by another
320 to 340 degrees to the right.

The hand learned anew, in the server's own code on self-play recordings that served for no choice of it (24 games on
six maps of each of two runs, 40 hours of bots with two seeds and 20 as recorded):

| | Recorded, no looks | Hand before | Hand now |
| --- | --- | --- | --- |
| Spins off ladders an hour | 0.00, 0.05 | 2.8, 2.7 | 0.05, 0.17 |
| Sweeps of 270 degrees or more one way, an hour | 0.7, 1.6 | 4.8, 7.5 | 1.0, 3.1 |
| Sweeps of 180 degrees or more one way, an hour | 11.4, 19.8 | 18.9, 38.1 | 12.7, 30.8 |
| First sight on de_dust2 and de_inferno, to the side, median degrees | 6.4, 4.5 | 5.4, 4.5 | 5.4, 4.6 |
| The same with height | 7.6, 5.4 | 7.4, 6.0 | 7.5, 6.1 |
| First sight on the four other maps, to the side, median degrees | 13.7, 16.9 | 12.3, 15.4 | 12.4, 15.7 |
| Likely places looked at within 1.5 s, % | 55.6, 60.7 | 65.8, 72.3 | 64.9, 71.5 |
| Rests over 2 s, % of resting | 8.8, 14.8 | 5.7, 7.1 | 7.2, 8.5 |
| Twitch bursts moving, in 10 min | 1.2, 9.2 | 1.7, 4.5 | 1.1, 3.8 |
| Told from people by turning | 0.773, 0.775 | 0.721, 0.742 | 0.714, 0.725 |
| Told from people by turning and the way walked | 0.764, 0.781 | 0.815, 0.845 | 0.814, 0.840 |

- The two numbers are those of the two runs. The detector's are of 12 games each on de_dust2, de_inferno and de_nuke
  and spread by 0.01, those of the way walked by less; there both hands had the way told as now.
- People spin 0.18 times an hour off ladders by the same count (4 in 22 hours). The few spins left are nearly all two
  looks one after the other, each about half a turn the same way.
- First sights and places are as with the hand before, within the spread. Rests are still too short.
- **The way walked against the view still gives bots away.** The keys of a recording were pressed for another view, so
  a replay overstates it, and it cannot tell what "everything" would be in games. In games yaw rate and velocity
  together told bots by 0.731 with the hand and 0.690 without looks, and 1.7 s after a turn bots with the hand still
  held forward in 50 % of cases and people in 65 %. The policy learned its keys with turns of its own. They can only
  come to fit the hand's by [self-play with looks on](#self-play-with-looks-on).

##### The view on ladders

On ladders the view jumped between 60 degrees up, level and 60 down, and to the sides by up to 180. The route did it,
not the policy, the looks or ZBot: it held only the forward key and steered by the view, so each part of a climb
(getting on, up, along the face to the landing, onto the floor, off) set another view within one command. Jumps faster
than 1500 degrees a second up or down, in about 25 hours of bots each:

| An hour of a bot | de_nuke | de_train | de_inferno | de_dust2 |
| --- | --- | --- | --- | --- |
| Without looks, first games | 22.1 | 4.1 | 0.2 | 0 |
| Without looks, second games | 19.7 | 5.2 | 0.3 | 0 |
| Looks and hand | 28.8 | 3.6 | 1.2 | 0 |

A spin needs 360 degrees within a second, so the count of spins showed about a tenth of them. The play records have a
row every 43 ms, which hides how fast a jump was: in the simulator it took one command.

People, in 150 recordings a map, look like this on ladders (medians of the rows):

| | de_nuke | de_train | de_inferno |
| --- | --- | --- | --- |
| Climbs up, down | 985, 302 | 1159, 411 | 99, 39 |
| Pitch going up (less than 0 is up) | -38 | -8 | -11 |
| Yaw from straight at the face going up | 45 | 29 | 92 |
| Pitch going down | 62 | 55 | 43 |
| Going down, looking more than 67 degrees away from the face, % | 93 | 87 | 76 |

The fastest they turned up or down in a climb was 180 degrees a second in the median going up and 215 going down, 354
and 358 in nine of ten climbs and never over 963; to the sides 293 and 473, and 731 and 811 in nine of ten.

The route now looks one way for a whole climb and steers by the keys. `nav_bench` on 13 maps gets the same number of
climbs to their landings as before, from the takeoffs and from around them, in the same time within 0.1 s in the mean
and 0.2 s in the slowest:

| | de_nuke | de_train | de_survivor | de_prodigy |
| --- | --- | --- | --- | --- |
| Climbs that landed, of those tried, before and now | 30 of 30 | 163 of 163 | 97 of 97 | 60 of 64 |
| Mean seconds before, now | 1.0, 1.0 | 1.1, 1.1 | 1.0, 1.0 | 1.3, 1.3 |
| Slowest before, now | 1.7, 1.9 | 1.7, 1.7 | 2.1, 2.2 | 1.6, 1.6 |
| Fastest turn up or down before, now | 12000, 350 | 12000, 350 | 6000, 350 | 6000, 350 |

- These are simulated climbs. In 12 [games](#results-in-games) with looks, 24.5 hours of bots, there was no jump by the
  count above, where 12 games before had 232, and by `bot_brain: moves` as many climbs landed, 99 % on de_nuke and 95 on
  de_train. The
  hatch at the top of de_nuke's ladder needs a look of its own, as the route and the policy's view alternate there.
- On de_inferno none of the simulated climbs landed, before or now, though people climb that ladder.
- When six bots want one ladder from both ends, all of them are over it in 13.1 to 13.6 s, before in 13.0 to 13.5 s
  (29 starts each). The last of them waits nearly the 10 s after which it goes another way.
- People begin to look up 0.3 s before they get on, and on de_nuke mostly climb with two keys, which is faster. Bots do
  neither.

##### Self-play with looks on

One run of 20 iterations has trained with looks so far; [its games](#results-in-games) stand with those of the keys. Such a
run needs

- `bot_brain_looks 2`, the default, on the training servers and the file as `botbrain/looks.bbintent`. A run without
  looks has to set `0`. The view
  is marked there as not the policy's (`overruled`), so only keys, fire and buttons learn from the time that looks
  steer; the view goes on learning in fights;
- a server module that charges and pays the policy for its own view alone. While looks steer there is no `LookCost`,
  and a turn counts from where the policy took over. `RewardCrosshair` is paid (`bb_bot_reward_view`) only if the
  policy turned the view in this decision and the one before, and so is `LookCost`. With looks off nothing changes, to
  the last bit;
- `--rate-parts all`, the default. The fit leaves out the view of decisions that looks steered, in what it corrects,
  in what it trains on and in what it prints, and takes their keys. With `keys` nothing would hold the view's chances
  in fights to people's. Of a replay with looks steering, 90 % of the decisions were left out for the view, and 88 of
  the yaw's cells were still corrected;
- no `--style-seconds`, see below;
- servers that keep up. With the hand they took 34.1 ms where they took 29.5, and below about 60 frames a second of game
  time turns run past their end.

The other terms stay as they are. Kills, damage, rounds, stalling and the costs of places do not ask who turned the
view. The style reward judges the hand's turns together with the keys, which is what the keys are to learn. The KL to
the reference counts the view everywhere, steered or not: nothing else holds it there. The trainer prints that KL apart
for the view the policy turned, the view it did not, and keys and buttons. The view was 0.7 to 0.8 of it for policies 3
to 20 of a run without looks. If looks keep the view from moving, the same `kl to reference` therefore stands for keys
that went much farther, so watch the part of keys and buttons.

**Forward after a turn needs no axis of its own in the table.** It was tried: the time since a turn of 40 degrees, up to
0.5 s, 1.7 s and later, in the forward and side cells with no enemy about. The judge was a replay of recorded play with
the hand's turns in place of the bots', fitted on one iteration and judged on the next. Forward let go a second, after
five fits in a row:

| Time since a turn | People's | Policy | Table as it is | With the axis |
| --- | --- | --- | --- | --- |
| Up to 0.5 s | 0.73 | 0.73 | 0.72 | 0.72 |
| 0.5 to 1.7 s | 0.73 | 0.65 | 0.65 | 0.68 |
| Later | 0.68 | 0.62 | 0.64 | 0.66 |
| Forward held 1.7 s after a turn, the keys replayed | | 63.7 % | 66.1 % | 67.1 % |

- In the same situation the policy already lets go about as often as people. The axis hardly moves it, and the last row's
  difference between the tables is within the noise of about 770 turns.
- Bots are in other situations than people. In games without looks an enemy was known after 28 % of their turns, and
  after 1 to 3 % of people's, as far as recordings tell. With nobody known they held forward after 61 %, professionals
  after 67 % and public players after 63 %; over all turns the bots did after 57 %.
- The replay does not show the gap that games with the hand have (49 to 50 %), so it cannot rule out that an axis
  would help there. Only games of a policy trained with looks can.
- `--style-seconds 2` is no way either. On the steered replay the style reward paid for letting go of forward after a
  turn, 0.05 to 0.07 from one decision and 0.08 to 0.15 with the two seconds, over three seeds, in units of the 0.14
  that the advantage spread by in the run the play is from. On the play as it was recorded it charged for it or paid
  nothing. Part of this may come from the replay, whose keys were pressed for another view.

So the style reward may teach bots to let go more at first. `--rates` holds against it, and forward has to be watched.

Look at forward 1.7 s after a turn, yaw rate with velocity, "everything" and spins, in games that served for no choice
and against games of the policy the run started from, with looks and without. Games of the trained policy without looks
are no measure: in quiet its own view hardly learns any more and moves away from people's, so they get worse by
themselves. In five steps on play marked as steered it sped up 1.32 times a second (1.09 after the same play unmarked,
people 1.08). For the same reason measure such a policy before playing it without looks.

If the looks file is missing the server says so once and plays on without. `view: the policy's in ...` in the
training log then stays near 0.93 of decisions, where steered play has about 0.1.

##### The first model in replays

What follows is of the first model, a file of version 1, with looks from 0.3 s and one of 8 draws, on
people's ways.

The model was trained on 328 recordings of professionals and 100 of public players in 2
minutes and 5.7 GB. It was judged on 115 and 45 others, with threat maps that hold no match
used here. The policy is the one the self-play of 2026-12-27 started from. The looks'
temperature and the weight of the second network were chosen on these judged recordings,
among about ten settings. The tables are over seeds 1 to 4 together, 1800 ways to an enemy
in sight and as many or nearly as many others, some drawn more than once. The spread is over
recordings; other random draws alone move the median first sight of a rein by up to 2
degrees:

| Professionals | Rests over 2 s, % of resting | Swings back within 1 s, a min | Twitch bursts, a min | First sight, median degrees | First sight over 45 degrees, % |
| --- | --- | --- | --- | --- | --- |
| People | 31.3 ± 1.7 | 7.0 ± 0.4 | 0.34 ± 0.05 | 3.2 ± 0.2 | 9.9 ± 1.0 |
| Policy, its rules | 26.2 ± 1.6 | 5.8 ± 0.2 | 0.24 ± 0.02 | 17.8 ± 1.2 | 28.7 ± 1.3 |
| Policy, no rules | 27.4 ± 1.6 | 7.7 ± 0.2 | 0.35 ± 0.03 | 19.5 ± 1.1 | 30.0 ± 1.4 |
| Looks alone | 38.8 ± 1.2 | 3.7 ± 0.1 | 0.10 ± 0.01 | 20.8 ± 1.8 | 32.7 ± 1.6 |
| Random looks alone | 21.2 ± 1.3 | 5.8 ± 0.1 | 0.05 ± 0.01 | 71.9 ± 2.1 | 64.8 ± 1.1 |
| Rein 0.3 | 32.5 ± 1.2 | 4.7 ± 0.1 | 0.19 ± 0.02 | 18.1 ± 1.1 | 28.3 ± 1.4 |
| Rein 0.3, person's looks | 33.1 ± 1.2 | 4.3 ± 0.2 | 0.15 ± 0.01 | 13.0 ± 0.8 | 21.7 ± 1.2 |
| Rein 0.3, random looks | 33.3 ± 1.1 | 4.2 ± 0.2 | 0.13 ± 0.01 | 24.0 ± 1.6 | 34.6 ± 1.4 |
| Rein 0.1 | 35.0 ± 1.1 | 3.2 ± 0.1 | 0.21 ± 0.02 | 19.7 ± 1.4 | 30.8 ± 1.4 |

| Public players | Rests over 2 s, % of resting | Swings back within 1 s, a min | Twitch bursts, a min | First sight, median degrees | First sight over 45 degrees, % |
| --- | --- | --- | --- | --- | --- |
| People | 30.8 ± 6.0 | 7.3 ± 0.8 | 0.55 ± 0.10 | 3.5 ± 0.5 | 10.3 ± 3.3 |
| Policy, its rules | 20.5 ± 2.0 | 5.0 ± 0.2 | 0.21 ± 0.02 | 17.3 ± 1.5 | 25.3 ± 1.9 |
| Policy, no rules | 22.4 ± 1.9 | 7.0 ± 0.3 | 0.28 ± 0.02 | 20.8 ± 1.4 | 28.4 ± 1.7 |
| Looks alone | 32.8 ± 1.8 | 4.8 ± 0.2 | 0.11 ± 0.02 | 18.1 ± 1.5 | 27.2 ± 2.0 |
| Random looks alone | 14.2 ± 1.2 | 6.2 ± 0.1 | 0.07 ± 0.02 | 73.1 ± 1.7 | 66.3 ± 0.8 |
| Rein 0.3 | 29.8 ± 1.8 | 4.1 ± 0.2 | 0.14 ± 0.02 | 18.2 ± 1.5 | 26.1 ± 2.2 |
| Rein 0.3, person's looks | 29.7 ± 1.8 | 3.8 ± 0.2 | 0.11 ± 0.01 | 13.3 ± 1.1 | 20.3 ± 1.7 |
| Rein 0.3, random looks | 31.3 ± 1.8 | 3.5 ± 0.2 | 0.11 ± 0.01 | 24.5 ± 2.1 | 33.3 ± 1.8 |
| Rein 0.1 | 32.3 ± 1.7 | 2.5 ± 0.2 | 0.12 ± 0.01 | 19.3 ± 1.8 | 27.1 ± 1.9 |

A twitch burst is five or more changes of the turning direction within a second, each turn
of a degree or more. Differences below are over the same recordings, for professionals and
for public players:

- **Rests and swings under a rein come from holding any goal.** With rein 0.3 a policy rests
  about as long as people, but it does so with random looks too, so these figures say nothing
  about where the looks go. Without a policy they do: random looks alone rest far less.
- **Learned looks beat random ones at first sight**: with rein 0.3 the median is 5.9 ± 1.2
  and 6.4 ± 1.2 degrees nearer.
- **They gain nothing over today's rules there**: 0.3 ± 0.7 and 0.9 ± 0.9 degrees farther
  with rein 0.3. The rein itself loses much of what looks could give: the person's own reach
  4 degrees when they turn the view alone, but only 13 with rein 0.3.
- **A tighter rein gains nothing at first sight either**: 1.9 ± 1.0 and 2.0 ± 1.2 degrees
  farther than today's rules with 0.1. It has fewer swings than people by half or more.
- **Learned looks alone have half the bursts** of today's policy, 0.13 ± 0.02 and
  0.10 ± 0.03 a minute fewer. That comes from the smooth turn, as random looks have fewer
  still. First sights are 3.1 ± 1.3 and 0.8 ± 1.0 degrees farther. With rein 0.3 there are
  0.05 ± 0.03 and 0.06 ± 0.02 bursts a minute fewer than today.
- Today's policy has no more bursts in the replay than people have, so by this count there
  is no fault here to mend, and only games can show whether bots look calmer. In their own
  games, with 31 ms between decisions rather than 43, the bots had 0.30 ± 0.04 a minute in
  the tenth iteration of that self-play. Those of the run before, after 39 iterations, had
  1.01 ± 0.12.

Rests here are cut short, as a way is at most 460 decisions long and its first 2 s are left
out. Compare them only within these tables, not with other tools' figures.

**Which model for which use:** one trained on its own views too (the default), for both. One
trained on people's views alone (`--rounds 0`) predicts the next look better, but with a
rein it has 0.3 swings a minute more, no nearer first sights and for public players 0.04 ±
0.02 more bursts. Turning the view alone, its looks go still: for professionals 49 % of
resting in rests over 2 s and 0.9 swings a minute (seed 1).

The loss of the next look over the 36 bins on the held-out recordings is 2.45 for
professionals and 2.41 for public players without own views, 2.62 and 2.57 with them.
Candidates lower it by 0.03 and the threat places among them by another 0.02 (± 0.004).
Whether an enemy can have reached a place, whether a teammate covers it, whether it is in
sight, how long ago it was looked at, and the corner an enemy is behind added no more
than 0.005 together; the threat places 300 and 600 units on along the way added 0.005
to 0.017, but are no features.

A `.bbintent` file is little-endian: `"BBINTENT"`, u32 version (4), feature version, inputs,
outputs, candidates, yaw, pitch and turn bins, 3 f32 of the parabola of a turn's log seconds
over log2(1 + degrees / 4), the 9 f32 between the tenths of turns about it, 8 f32 of how looks
are drawn (temperature, part of the usual miss, power of the second network, degrees to
either side and up and down that count for it, pull a second, number of draws, chance of an enemy
from which on [where one comes counts in full](#how-likely-an-enemy-comes-at-all)), then for both
networks mean and scale of the inputs, a u32 count of layers and the layers as in a
`.bbmodel` file. The hand's two networks follow in the same form: 36 inputs, then these and the 37 bins of the yaw
rate, each with 37 outputs. Version 3 ends there. Version 4 goes on with a u32 count of maps with sights, and with 0 it
ends there. Else 6 f32 of how looks are drawn by sights follow (part of the draws that go where the third network
expects an enemy, patience, reach, and power, pull and number of draws in place of those above), then that network in
the same form, with the 365 inputs of the map after those of the other two and 72 outputs, then the maps. Each map is a
u32 CRC of the `.bsp` file as `.bbthreat` files have it, then for terrorists and for counter-terrorists a u32 count of
points, their 4 f32 (place and weight), a u32 count of cells and for each 3 i32, its place over 96, 96 and 80 units
rounded down, and 2 × 72 u8, how often an enemy came into sight from it in each direction of 5 degrees from -180, in
people's games and in bots'. A file of version 4 may have the chance without sights or sights without the chance (0);
the tool writes a file with neither as version 3. Files of versions before 4 also lack the f32 of the chance, and their
second network always counts in full. Version 2 ends before the hand, and its looks turn the view without one; the tool
writes a file without a hand as version 2, and refuses to write one with sights or a chance. Version 1 also lacks the
other f32 of how looks are drawn and is read as 0.7, 1, 1, 10, 1000, 0 and 8, which
gives the same looks as before. A game or tool refuses files of versions later than its own.

#### Rollout file

A rollout file (`bb_recorder_create`) is little-endian: a 64-byte header,
`"BBROLL\0\0"`, u32 version (1), u32 header size, u32 feature version, u32
feature count, u32 output count, u32 record size and f32 decision seconds,
then one record per decision, each bot's in the order it decided:

| Field | Bytes | Meaning |
| --- | --- | --- |
| Episode | 4 | u32, one number per life of a bot in the file; a teleport (`bb_bot_forget`) starts another |
| Time | 4 | f32 snapshot time |
| Reward | 4 | f32 total of `bb_bot_reward` and `bb_bot_reward_view` while the decision held |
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
  with their tests (`tools/tests/test_botbrain_*.py`, and `fake_hlds.py` beside them, the
  server that `test_botbrain_measure.py` runs). The fixture, which also
  compiles `navtool`'s sources, and both tools find the library through
  `CSE_ROOT` and `Sources.cmake`, and include
  `cmake/PlatformDefaults.cmake` and `cmake/MSVCDefaults.cmake`: copy those
  two as well. Copied this way into an empty folder, the fixture built and
  passed, `demo2snap` built, and the Python tests passed with NumPy. Since then
  the fixture has twelve tests of the game side, `grenade_rules_tests` (with `fake_game`, a
  stand-in for the little of the game that `bot_brain_grenades.cpp` and
  `bot_brain_grenade_log.cpp` need), `weapon_choice_tests`,
  `fire_line_tests`, `turn_limit_tests`, `beside_tests`, `blocked_tests`, `command_clock_tests`, `bot_watch_tests`,
  `bot_type_tests`, `skill_tests`, `bot_seed_tests` and `sight_tests`, which compile `bot_brain_weapons.cpp`, `bot_brain_fire.cpp`, `bot_brain_turn.cpp`,
  `bot_brain_beside.cpp`, `bot_brain_blocked.cpp`, `bot_brain_clock.cpp`, `bot_brain_watch.cpp`, `bbot_type.cpp`, `bbot_skill.cpp`, `bbot_seed.cpp` and `bbot_sight.cpp` of
  `src/cstrike/regamedll`: leave them out with their lines in the fixture's `CMakeLists.txt`.
- Leave the game side here: `src/cstrike/regamedll/bot_brain_adapter.*`,
  `bot_brain_grenades.*`, `bot_brain_grenade_log.*`, `bot_brain_nav.*`, `bot_brain_senses.*`,
  `bot_brain_watch.*`,
  `bot_brain_weapons.*`, `bot_brain_fire.*`, `bot_brain_turn.*`, `bot_brain_beside.*`, `bot_brain_blocked.*`,
  `bot_brain_clock.*`,
  `bbot_type.*`, `bbot_skill.*`, `bbot_seed.*`, `bbot_sight.*`, the tests `test_bot_type.py`, `test_bot_clock.py`,
  `test_bot_beside.py`,
  `test_bbot_silence.py`, `test_bbot_sight.py` and
  `test_bbot_hurt.py` in `tools/tests`, the hooks in
  `cse.patch` (`BotBrain_RegisterCVars`, `BotBrain_ServerActivate`, `BotBrain_ServerDeactivate`,
  `BotBrain_OnEvent`, `BotBrain_Frame`, `BotBrain_BotMayJoin`, `BotBrain_RoundRestart`, `BotBrain_KickBots`,
  `BotBrain_MapLearned`, `BotBrain_LearnerLeft`, `BotBrain_EasiestProfiles`, `BotBrain_Silent`,
  `BotBrain_CommandDue`, `BotBrain_SetsCommandRate`,
  `BotBrain_ExecuteCommand`, `BotBrain_LimitsWeapons`, `BotBrain_WantsPrimary`,
  `BotBrain_PrimaryToBuy`, `BotBrain_PistolToBuy`, `BotBrain_TakesDropped`, `BotBrain_Overlooks`,
  `BotBrainGrenades_Throwing`, `CBotManager::GetSmokeClouds`) and the deployed
  models under `src/deploy/zbot/cstrike/botbrain`. In
  `cmake/targets/cs_server/ReGameDLLTarget.cmake`, link the library from
  its new place, as a subdirectory, an installed package or a prebuilt
  archive.

A new host tells the library what hides players, as the adapter does: the clouds of
smoke each frame (`bb_world_set_smoke`) and who is blinded (`BB_PLAYER_BLIND`). One
that tells neither has bots that see through both.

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

Live bots are best judged over many rounds, for which there is
[a tool](#measuring-bots). A dedicated server started with
`-timescale <x>` runs its clock `x` times as fast as real time (0.1 to 16),
so ten minutes of play take 2.5 at `-timescale 4`; the server needs the CPU
for `x` times its usual frame rate, and players on it see the game sped up.
Without the option the clock runs as usual. Compare sets of games with
[`navtool summary`](#looking-at-it), and leave out those it calls slowed: there bots
decided too rarely.
