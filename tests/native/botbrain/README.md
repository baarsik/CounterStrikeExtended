# Bot brain interface and demo reading

The fixture compiles the [bot brain library](../../../docs/bot-brain.md) sources
listed in `cmake/targets/botbrain/Sources.cmake`, with no engine or GameDLL code.
It checks world and bot lifetimes, rejection of null and unsupported arguments,
that pass-through returns the fallback command field for field, and that
malformed snapshots and non-finite commands fail without changing the caller's
command. `c_header_check.c` compiles the public header as C99. `map_tests` builds a
synthetic BSP (a room with a pillar, a glass wall brush entity and two
visibility leaves) and checks loading, rejection of malformed and cyclic node
graphs, shared clip subtrees, hull traces against the engine's distances, sight
lines and potential visibility. It also writes a version 5 navigation mesh and
checks area lookup, one-way routes, ladder links and malformed files. For the
generated navigation it checks clear spans, the movement simulation (running
speed, jump height, stamina, ducking in the air, walls), which links a player
can take under other gravity and speeds, the graph and a path around the
pillar pulled tight, and a simulated player led by a route onto a box it
steps, jumps and crouch jumps onto, and not onto one too high. Brush entities
added to that room check gaps onto higher ground, a drop out of a tunnel that
stays ducked, for players of different speeds, and is taken only where no other
way is quicker, and a climb that goes on when its goal is taken away.
`ladder_climber.h` moves a player on ladders by the game's rules. With it the
checks lead a player up and down ladders whose landing is over the top, beside
the ladder, in front of it, half way up, under a low ceiling or just off the
face, at 10 and 50 ms a frame, and one that was caught on a ladder off it. From
places around the takeoff, standing and running, nothing throws it up or lets it
fall on the way down, a corner does not hold it and a narrow ledge does, and of two
places as near to a ladder every platform takes the same; it fails at
once where it is cut off from the ladder, and leaves the exit with a level view. They
also cover which ladders the graph lists and on which side each is climbed. Further
checks cover paths with delayed links, how a route reports moves that landed or
failed and what it then avoids, that it starts afresh in a new round or when its
player is suddenly elsewhere, and that it begins nothing while the game holds
the player. A route given the world's live state must ask the same as one
without it as long as nothing happens. Rooms with breakables check what each
trace mask makes of them, paths through, around and over them whole, broken and
unbreakable, what breaking costs, and that they leave every other link as it was.
A simulated player breaks a grate with a gun and with a knife, also one before a
raised vent and one that leaves the middle of its box empty, never attacks
beside it, gives up one that does not break or that it gets no view of, waits for
a teammate and for the end of a fight, and leaves alone what its way does not
lead through. Players led by a graph that does not know of a wall find a way
around it: the first closes nothing for others, the second does, and a third goes
around at once. Further checks cover who confirms a report, how long a block lasts
and is remembered, that a player that walks through a block opens it both ways,
that people, doors and pushes off the way leave none, that a walk is blamed up to
the border before a jump or a breakable, that players keep a way where there is
only one, and jumps and breakables that two players failed at.
`botbrain_tests` checks the events, the freeze period, new rounds, pushes and the
state of breakables through the C interface, with the map's CRC and the names of the
moves.

`ladder_turn_tests` checks who may climb a ladder when, as requests and replies,
and leads several simulated players that block each other's way over ladders: from
both ends at once, among people who camp on the ladder, climb against them or
come and go at random, to another ladder where that is quicker, and in fights;
off a ladder at a floor half way up, past its hole; and through a doorway and
round a corner before one. Nobody waits on the lift beside a ladder. A bot in a
fight beside a free ladder must not count that as waiting, nor keep its turn while others wait, and four in line at one end
must all come to a stand.
Nobody may wait longer than 10 s or stay on a ladder longer than a climb and the
way back take.

Learned ways are checked over a gap that lies in none of the generator's
directions: without the way nothing leads over it, with it a simulated player
that a route leads lands from eight directions, standing and running, runs
through where it comes along the way, slows down where it does not, does not duck
for the ground beside it, goes elsewhere or behind while a teammate runs up, goes
on when it is held up beside the start, gives up one that a wall ends, and gives up
its run-up, but not its jump, when it may take no ways any more. The check refuses a
way that hurts, one that only lands from the very start of its run-up, and one that
only lands with short frames, and it stops when its frames are used up. Files
that are cut, too long or hold values out of range, and ways too long, too high,
through a wall, from the air or within one area must leave the graph as it was, bit
for bit. `way_audit_tests` writes recordings of simulated players on the same map
and checks that the audit learns the jump from three of them in two recordings, and
not from two, nor where it saves too little or a known way is as good, nor when the
file is full, nor from a player that was lifted, passed a wall, was put elsewhere,
died, was unseen for a moment or stood on a crate; that flags which come late or
are missing change nothing; that recordings of another map or cut ones count for
nothing; that two runs write the same bytes; and the command itself.

Lifts are checked with one that moves by the rules of the game's doors and
buttons, from a floor to a ledge and as a cage over a pit. Which doors are lifts,
their stops and buttons, which of them are ridden and which way, what a ride costs,
and which ground lies under them come first. Then a simulated player rides up and
down with the lift there, away or sent away. Up to five of a team share it, from one
floor or both: nobody may be under the lift, half on it while it moves or hurt, and
all must land, but for the last of a crowd that needs a third trip. When somebody
else sends it off a player that is caught half on it must be off its edge at once, and
so must one that was hit at any moment on its way onto it and stood still in the
fight. A lift that does not come, halts on its
way or vanishes must be given up in time, a fight or a changed goal must not take a
player off a moving one, a player that fights beside a lift it has called must stay
beside it, whether it walks to its route's goal or along its way, and not plan at
every command, and bots must go round ground that a lift
comes down to.
Players go through a teleport, but not where it leads nowhere, and a map without
lifts keeps its graph bit for bit. Last, a player crosses a grate, a ladder, a
learned way and a lift in one map, twice with the same results.

`nav_bench <maps dir> <map>...` is not a test: it generates navigation for
real maps (`<map>.bsp` with ZBot's `<map>.nav`) and reports build time,
links, what breakables add, which ladders a simulated player gets up and down
from their takeoffs and from around them,
coverage against ZBot's mesh, paths between the
goals, for a player that breaks things too, how long planning them takes, with
and without delayed links, what it costs that one walk of them is blocked, and how
long a route takes to look at a push. It lists a map's lifts with their stops,
buttons and rides, and with `--points x,y,z x,y,z map.bsp` it measures the way between
two places of a map without a `.nav`. With `--ways <directory>` first it also builds
each map with the ways of `<map>.bbways` there, and compares build time and paths.

`demo_container_tests` walks a synthetic demo holding every frame type, checks
that malformed demos are rejected, and round-trips a snapshot file through a
scratch directory. `demo_parser_tests` checks bit reading, delta descriptions
and decoding, weapon model mapping, and parses synthetic server messages
(serverinfo, delta descriptions, user messages, resources, full and delta
packet entities) into snapshots, and pairs snapshots with the recorder's
previous and response commands by client frame. `features_tests` checks the feature layout and names,
rate bins, action and command conversion, half rounding, the observer on the
synthetic room (rays, routes, visibility, memory, gaps), and exports training
samples from a synthetic snapshot file. It builds a threat map from that file,
round-trips threat files and checks that mismatched ones are refused, and
checks the threat features and the threat place nearest the crosshair. It
also loads a constant model,
checks that malformed and mismatched models are refused, and runs a learned
bot through the C interface. The synthetic map and navigation
builders live in `map_fixture.h`.

`nav_tool_tests` compiles `tools/navtool`. It adds faces to the synthetic map
and checks which are kept, that every wrong index, size or number is refused,
and that 10,000 damaged files are read without harm. It reads the exported JSON
back, compares it with the graph and finds the routes again from its numbers
alone, also through a breakable, over a lift and through a teleport, compares the
ladders and lifts, checks that a hostile name cannot leave the page's data, and reads server
logs and audit reports, whole, cut and damaged. Last, it runs the command in a
scratch directory.

`nav_viewer_tests.js` runs the script of the tool's page `viewer.html` with
stand-ins for the browser and WebGL. It checks that the page refuses damaged
files, that its self-check notices a changed link, what it counts for
breakables and for the wait for a lift, what it says about a link's ladder or lift,
that an address brings back
the layers and the ends of a route, also when the areas have other numbers, and
which ground a click can choose. It also checks that the page's WebGL programs are
given all they declare, that an error in one is reported with its name and the
driver's log, and that the page draws again after a lost context, but not what it
draws. The test
needs Node.js; without it CMake says so and leaves the test out. Run by hand, it
also compares the page's routes with the library's in real exports:

```sh
node tests/native/botbrain/nav_viewer_tests.js tools/navtool/viewer.html de_nuke.nav.json
```

Real demos are not part of the fixture; check them with `tools/demo2snap` as
described in the library documentation.

Release and Debug profiles are explicit; optional ASan/UBSan uses
`CSE_ENABLE_SANITIZERS=ON` with Clang or GCC. The GameDLL adapter and its
ReGameDLL hooks are not covered here.
