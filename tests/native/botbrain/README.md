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
face, at 10 and 50 ms a frame, and one that was caught on a ladder off it. Ladders
read its keys as bits, relative to its view, and whichever way it looked before,
its view turns no faster than people's on ladders and its keys do not flicker. One
that was caught gets off as fast when its route is updated twice at the same time, as
the server does when the first update gives no way, and is slow for no more than a
moment where it has to turn round. From places around the takeoff, standing and running, nothing throws it up or lets it
fall on the way down, a corner does not hold it and a narrow ledge does, and of two
places as near to a ladder every platform takes the same; it fails at
once where it is cut off from the ladder, and leaves the exit with a level view. A ladder that leans away from
its climbers, as on de_inferno, is touched only inside its box, by the game's rule
and by `ladder_climber.h`: a bot that looks elsewhere gets onto it and up it. A free-standing upright ladder is
climbed from behind too. They
also cover which ladders the graph lists and on which side each is climbed. Further
checks cover paths with delayed links, how a route reports moves that landed or
failed and what it then avoids, that it starts afresh in a new round or when its
player is suddenly elsewhere, and that it begins nothing while the game holds
the player. They also cover what a route tells of a move for the log: how often its player
tried, from where, how fast and how high, also when it stayed, fell while it lined up or
came down too low, and the next point of the way. A route given the world's live state must ask the same as one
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
Players jump onto a box beside a ramp from places all around, at three frame rates, and
only from ground from which it is in reach. They rest before a high jump and not before
a low one, which they take running and, on their way up already, without another jump.
They brake over a very small top, go on in from an edge they land on, stay on small
tops, and give up after two jumps where a map is higher than its graph says. A graph's
jumps are tried: one that never lands is left out where stairs join the two places and
dear where nothing does, of two takeoffs the sound one is taken, and a path counts the
rest between two jumps. The jumps begin beside a learned way, and a player that is held
under the only takeoff there is does not plan that for ever. One whose jumps are taken
away for up to 2 s gets up after that, with one try. One that is held past the landing of
a drop goes on from there, and not back to it. A learned way that runs up in the way
of another one costs more than a jump to the same place.
`botbrain_tests` checks that a graph has the same checksum each time it is built and
another with a wall moved, the events, the freeze period, new rounds, pushes and the
state of breakables through the C interface, with the map's CRC and the names of the
moves, which clouds of smoke a world and which hostages a coordinator refuses, replaces and
clears, and that a route
rests a tired player before a jump and refuses stamina that is no number. A map is
checked without its navigation mesh and without making a world: a whole one passes, and one cut
short, an empty one and what is no map are refused.

`ladder_turn_tests` checks who may climb a ladder when, as requests and replies,
and leads several simulated players that block each other's way over ladders: from
both ends at once, among people who camp on the ladder, climb against them or
come and go at random, to another ladder where that is quicker, and in fights;
off a ladder at a floor half way up, past its hole; and through a doorway and
round a corner before one. One that has to turn back goes on looking the same way, and
one that jumps off turns its view no faster than people do. Nobody waits on the lift beside a ladder. A bot in a
fight beside a free ladder must not count that as waiting, nor keep its turn while others wait, and four in line at one end
must all come to a stand.
Nobody may wait longer than 10 s or stay on a ladder longer than a climb and the
way back take.

A player whom hostages follow goes up steps rather than by a crouch jump or a ladder,
takes those where there is no other way, still jumps onto a low box, and its route plans
anew when hostages begin or cease to follow.

Between turned walls no way cuts a corner, and a player that is led along it is on
time.

Players that see where their way leads up to 0.12 s late run along a wall to a doorway in it and
get through. One that stands before a step with a face a little off upright, which holds it there, runs up
for it, and one that comes running is led straight on. One that is put back down each time it gets up a ledge takes the stairs then,
but where the ledge is the only way it keeps that. One that runs behind another as fast as
itself is still led round corners.
Straight walks end for places far off and for ones that are no numbers, and one in a map of many
breakables, of which one is gone, costs no more than a few traces.

A gap that takes a run-up is crossed from anywhere near its takeoff, and not tried where
there is no room to run, unless a jump from a stand does it, as down from a sill. Legs
that are tired from a jump rest before one that needs them.

Ducked, a player hops off a high ledge and over the edge above a ladder instead of
creeping, but creeps where the height of the hop would make the landing hurt.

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
from their takeoffs and from around them, how the jumps a graph is made of were
tried, coverage against ZBot's mesh, paths between the
goals, for a player that breaks things too, how long planning them takes, with
and without delayed links, what it costs that one walk of them is blocked, and how
long a route takes to look at a push. It lists a map's lifts with their stops,
buttons and rides, and with `--points x,y,z x,y,z map.bsp` it measures the way between
two places of a map without a `.nav`. With `--ways <directory>` first it also builds
each map with the ways of `<map>.bbways` there, and compares build time and paths.
With `--jumps` first it leads a player over every jump of the graph from around its
takeoff and says how many land, by rise.

`demo_container_tests` walks a synthetic demo holding every frame type, checks
that malformed demos are rejected, and round-trips a snapshot file through a
scratch directory. `demo_parser_tests` checks bit reading, delta descriptions
and decoding, weapon model mapping, and parses synthetic server messages
(serverinfo, delta descriptions, user messages, resources, full and delta
packet entities) into snapshots, where a recorder who watches others is dead, and
pairs snapshots with the recorder's
previous and response commands by client frame. `intent_tests` checks held looks against `intent_table.h`,
what `tools/botbrain_intent.py` makes of the same made-up networks, features and random numbers, over 40 decisions
and three more sets of 24, within 0.0001; `make_intent_table.py` writes that table again. The table also holds what
`tools/botbrain_hand.py` draws with a made-up hand. It also checks when a look is left, which
moves of a place it goes along with, and that broken files are refused. A made-up map of sights in the synthetic room
goes the same way: what is told of it from 12 places round the pillar, against `tools/botbrain_sights.py`, and 40
decisions of looks that go by it. A step that is about to open a hidden place turns looks there, at its height; a look
is drawn elsewhere once it has lasted a while, and less to what is far off; and a map that the file does not know
gives the looks of the file without sights. A step into a wall must tell nothing of what is behind it, or only what half
of the step opens, and over a low wall the same spot must tell a standing player more than one that ducks, whichever
asks first. A map with a weight below 0 or with a point more than fits is refused, as is a file of more than 256 maps.
Two more tables of the same kind have a file that tells how likely an enemy comes, one without sights and one with; the
less likely, the fewer looks go where one is expected and the weaker its pull, with sights and without. A file of
version 4 may hold either or both; one that leaves out the number of its maps, or of version 3 that calls itself 4, is
refused. `features_tests` lets a bot on a map with sights look where its file says enemies come into sight, and
elsewhere once it has walked to where they come from there. It also walks one toward a corner, with looks that turn the
view and with looks that rein the policy in: its view must be on a place as that opens to its eye, over a wall that its
middle does not see over.
`features_tests` checks the feature layout and names,
rate bins, action and command conversion, half rounding, the observer on the
synthetic room (rays, routes, visibility, memory, gaps), and exports training
samples from a synthetic snapshot file. It builds a threat map from that file,
round-trips threat files and checks that mismatched ones are refused, and
checks the threat features and the threat place nearest the crosshair. It checks
which lines smoke blocks, at the lengths on both sides of the limit, and that a
player behind smoke or before a blinded one is not visible, called out, looked at,
found (the bomb) or fired at for longer than half a second, while where it was seen,
where teammates are and heard gunfire stay known, and that a world without clouds
gives the same features as one never told of any. It counts a bot's decisions. It checks which turns a held
look reins in, 0 to 100 degrees off it; that a bot with looks off, or with none for the enemy it sees, plays
and records to the last bit as one that knows of none; that a look that turns the view does so evenly, never
back, and leaves the keys to the policy; and what ends a look and when the next begins. It checks that the
policy is drawn to the look's end, left and down; that the rules on corners and on turning round and round rest
only while a bot has a look; how far turns run past their end at 60, 43 and 15 commands a second; and that a
view on a threat place keeps to it as the bot runs past, but does not jump along at the border of two areas.
Made-up hands that turn by one thing they are told check what the bot tells a hand: the way left to the side and in
height, also when decisions come late, the size of a turn and the time left for it, its own last turn and how long
it rested, and that a look left while the view turns goes to the right place. Once an enemy is in sight or the
host turned the view, nothing is left of the hand's speed within the decision.
A recorded bot is neither charged nor paid for a view that looks turned, and is as before for its own.
It checks
that skills out of range are refused, which turns a bot's settle time and pre-aim cut make likelier
or less likely and by how much, that a bot whose model prefers fast turns, as the shipped policy
does, turns onto an enemy more slowly the longer it settles, turns away from it or back no more often
and still arrives, and that a skill of zero, one that settles in 0.1 s and one told again
at every decision play the same to the last bit. It checks that a bot with a reaction
sees, remembers and fires at nothing new while an enemy is pending, and sees what one without
sees from the first decision after, also at a server's 40 ms frames; how time in sight adds up
over breaks; that an enemy behind the bot uses up none and that one that died or left is new
again, as is everyone once the bot died; what its rules add to the odds of every decision, seeing
or not; what a reaction changed while the bot plays does; and what the bot tells of the enemies
it knows. It checks that a team hears of an enemy from a bot told to notice late only once it
has noticed, and from everybody else at once, and that what is told of one bot changes
nothing for another; that a callout about a pending enemy, and its place in a route's lookout,
reach the bot only where the enemy was heard, and that its gunfire does not make the bot notice
it sooner or later; that a route told of the same pending enemies before every lookout still
moves on to its next place; and that such a bot playing with its team notices at the same
decision as alone. It checks that a bot with a reaction turns to an enemy that hurts it from behind,
silenced, out of hearing or right behind it, knows it in the middle of its area, or where it stands
if that is near, and neither notices it nor fires sooner; that one that just lost sight of the enemy
it fights goes on firing when hit; that no teammate learns of a hit, and that the call
changes nothing for a bot without a reaction, a dead one or an entity that is no live
enemy. It checks
who fetches hostages, keeps the role, takes one more on the way or brings them home, when
a person is left to, that such a bot neither backs others up nor rotates and counts as
placed, how long it waits for those behind, and that a coordinator told of no hostages
draws as before. It
also loads a constant model,
checks that malformed and mismatched models are refused, and runs a learned
bot through the C interface. It replays a recording with that bot twice and with another
seed, reads the lines of the file and the onset in the rollout back, counts what its
rules had to go by, and checks that the coordinator is heard though the recording leaves
an enemy out, and that recording the rollout changes nothing. The synthetic map and navigation
builders live in `map_fixture.h`.

`features_tests` also has a coordinator go by where its bots went: it sends a bot on the way it runs, lets
one that stood stay, and leaves people and a coordinator without the numbers as they were. It asks for replays whose output or rollout is each file the replay
reads, spelled otherwise and over links, or the other output: all are refused with every
file left as it was. `output_check_tests` checks the comparison of paths behind that, for
files that are there and that are not.

`play_record_tests` walks a player through the synthetic room at 10 ms a command and checks the
rows of its play record: how far apart they are, turns over the 180 degree seam and on a clock
of their own while the server's jitters, and that a press of one command is in one row,
wherever it falls and also when only its buttons are told. The movement keys of a row are those
held, whatever the move values. No row may come from before the player has walked 16 units at
one go, however long it creeps, hops and slides in the freeze period, or span a death, a
teleport, a change of team, a clock that goes back or skips, or a new round that puts a
survivor back near where it was, which only the round's timer shows; a timer that runs, has run
out or is unknown starts no episode. While the server's clock stands still, as in a paused
match, there are no rows after the first 0.25 s, though packets 0.2 s apart break nothing. An
enemy that only a teammate sees must not show, while smoke and flashes must change nothing. The
header and a row of the file are read back by hand. A `.bbsnap` recording of a walk must give
the very file the same commands give live, with another player where the recorder saw it, a
press known only as the reply to a message in the right row, turns timed by the recorder's
clock, and frames that cannot be used passed over.

`nav_tool_tests` compiles `tools/navtool`. It adds faces to the synthetic map
and checks which are kept, that every wrong index, size or number is refused,
and that 10,000 damaged files are read without harm. It reads the exported JSON
back, compares it with the graph and finds the routes again from its numbers
alone, also through a breakable, over a lift and through a teleport, compares the
ladders and lifts, checks that a hostile name cannot leave the page's data, and reads server
logs, older ones too, and audit reports, whole, cut and damaged. It compares the summary of
made-up games with numbers worked out by hand, with each of its warnings. Last, it runs the
commands in a scratch directory, where the summary and the export must count the same.

`bot_watch_tests` compiles `src/cstrike/regamedll/bot_brain_watch.cpp`, which decides what
the server's log tells of learned bots and writes it, without GameDLL code. It checks when
a stay is told of, with each cause and each end, which destinations without a way are, and
what a round adds up to, without the time in which nobody counted, and has `navtool` read
back every kind of line, the longest ones too, with hostile names in them.

`weapon_choice_tests` compiles `src/cstrike/regamedll/bot_brain_weapons.cpp`, the
rules by which the server's learned bots buy and swap primary weapons, which
include no GameDLL code. It checks which weapons count as learned, that over all rolls
each is drawn as often as players had it, what a bot buys with how much money at the
game's prices, that it buys nothing its team or the server's owner does not allow, the
profile's favourite, what is tried after a refused buy, which weapons a bot replaces
when buying and which it swaps for one on the ground.

`turn_limit_tests` compiles `src/cstrike/regamedll/bot_brain_turn.cpp`, which limits how far
rules turn a bot within a second. It checks a half turn from rest, turns chained the same way
and back, that a second later and after a death or a new map nothing of it counts, and more
commands than a server runs.

`beside_tests` compiles `src/cstrike/regamedll/bot_brain_beside.cpp`, which tells what a bot
in self-play pays for being in a teammate's way. It checks the price by distance at an opening,
where it falls evenly from 60 to 130 units, and on open ground, the 100 units/s of each of the
two from both sides, from when in a round on, that nobody pays with an enemy in sight, for each
part of the adapter that can move a bot whether it pays, and what counts as an opening, turned
16 ways.

`blocked_tests` compiles `src/cstrike/regamedll/bot_brain_blocked.cpp`, which tells when a bot that
plays a version 2 model holds movement keys and gets nowhere, and which keys free it. It checks how long
that takes for each set of keys, that a bot which gets on, stands without keys or climbs is left
alone, that a short release does not start the count again and a long one does, the order of the
directions tried with and without a way, and that its own keys count again once it is free.

`turn_network_tests` checks version 2 models: logits against `turn_table.h`, which
`make_turn_table.py` writes with the arithmetic of `tools/botbrain_turns.py`, to 4 decimals, with and
without speeds and sums of past turns, and with places told by a table and by their shape; files cut
short or with any wrong size, number or trailing bytes, which are refused; decisions at 60, 100, 500 and
1000 frames a second; and that a bot holds the turn and keys drawn, with its past turns forgotten
after a gap or a death but not when a server is late; and that a bot is told the turn that was
really made and the keys that were really held where the game ran another command than its own, but not
of a view that the game set. It checks what a table of places says around the crosshair, standing and running, which
such files are refused, that only a world with one for its own map goes by it, and that a bot
keeps one row of habits for a life and draws another for the next. Its argument is a folder for the files it writes. Run `make_turn_table.py` again when the
network's inputs change.

`command_clock_tests` compiles `src/cstrike/regamedll/bot_brain_clock.cpp`, which makes up for
the part of a millisecond that the game drops from each command of a learned bot. It checks
that 10,000 commands 5 to 30 ms apart, on maps that run for up to 60 hours, last as long as the
time that passes, to within 1 ms, that none gets more than 1 ms more, and that a gap or a clock
that goes back starts it again.

`fire_line_tests` compiles `src/cstrike/regamedll/bot_brain_fire.cpp`, which tells whether
an attack may hit a hostage. It checks shots at one, past one on each side, near and far,
over one's head and with the back to one, one that stands before or behind the player hit
first, and that it holds back whatever a slash with a knife would hit. For every weapon
it checks a hostage right behind that player: in danger from the rounds that go through
the player, up to the distance at which they no longer do, unless they hit a shield. It also
checks when a teammate in the way holds back a shot or a slash.

`bot_type_tests` compiles `src/cstrike/regamedll/bbot_type.cpp`, which tells which bot plays
and whether one may join, without GameDLL code. It checks how the setting is read, that a
new type counts at once in a game without bots and at a round's start in one with bots, who
are told to leave once, and that a type changed and changed back within a round changes
nothing. It goes through every case of a missing model, map or `.nav`, with and without bots:
only where the `.nav` alone is missing one bot may join, to learn the map, and not again after
that. Every refusal that lasts must have a reason that names what is missing and fits into a
chat line, and nothing else may have one. For a `.nav` that does not fit the map the reason
says to delete it.

`stops_tests` checks where learned bots stop: how open each place of a small grid is, the factors for each age
of the round, that broken files and those of another map are refused, how much more or less often keys drawn from
even odds end in a stand or end one, and bots that play in the room. With factors of 1, with the setting off, with
one of the two files, in a round of unknown age and on a map loaded anew they send the same commands as without
any of it, to the bit. The rule stays out of the first 10 s, and off ladders, grenades, moves of the host's,
places nobody was at and enemies the bot knows of. It comes back after a move of the host's, once an enemy is dead
and 5 s after the bot lost sight of one.

`keeps_way_tests` checks bots that keep to their way: that of keys drawn many times each pair has the odds it had
times its factor, for ways ahead, behind and to the side, at another temperature and together with the stops' factors;
that the view and the buttons are drawn as before; and that a learner is told what the keys were drawn from. Bots that
play in the room send the same commands as without it, to the bit, with the setting off, where the host tells of
no way, when slow, on a ladder, with a grenade, behind a teammate and while they know of an enemy, and leave it for 3 s
after something held them up, but not in a new life. `features_tests` checks that a coordinator that plans by people's
numbers sends a bot on the run back less often, and goes by its model alone while the team hears an enemy fire, and
that a team knows of an enemy for 5 s after one was seen or heard, but not once it is dead or the round is over.

`skill_tests` compiles `src/cstrike/regamedll/bbot_skill.cpp`, which reads the lines that say
how good learned bots are at each difficulty, without GameDLL code. It checks the four
built-in lines, that the settings' default texts say the same to the last bit, words in any
order and left out, and that a wrong word or number refuses the
whole line with a short, plain message that names it, whatever the line holds and also where the
locale has a decimal comma. The factors that make single bots differ must be the same on
every platform. Expert must give a reaction of 0, a settle time of 0.1 s and no pre-aim cut to
the last bit for every bot, and the library must take the skill of every bot under every
valid line. It also checks which level a team plays at and that a line is told of once until it
changes.

`bot_seed_tests` compiles `src/cstrike/regamedll/bbot_seed.cpp`, which makes the seeds of bots whose
model draws whole turns, without GameDLL code. The seeds must be the same on every platform, those of the
bots of many starts of a server must all differ, and so must the numbers that two starts take from the clock.

`sight_tests` compiles `src/cstrike/regamedll/bbot_sight.cpp`, which tells which enemies ZBot
must overlook under a bot with a reaction, without GameDLL code. Only one the library lists as
noticed, by a decision not older than 0.25 s, is not overlooked: neither one still pending nor
one out of sight, also when ZBot saw it a moment ago. One that died in sight stays seen, any
other dead one does not, and a teammate is never overlooked.

`nav_viewer_tests.js` runs the script of the tool's page `viewer.html` with
stand-ins for the browser and WebGL. It checks that the page refuses damaged
files, that its self-check notices a changed link, what it counts for
breakables and for the wait for a lift, what it says about a link's ladder or lift,
that an address brings back
the layers and the ends of a route, also when the areas have other numbers,
which ground a click can choose, and that moves that landed stay apart from the stuck
places, which are sorted by count or by seconds. It also checks that the page's WebGL programs are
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
