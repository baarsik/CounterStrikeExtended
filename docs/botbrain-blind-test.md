# Blind test of bots' play

The [detector](bot-brain.md#telling-bots-from-people) says how well bots can be told from
people. It does not say which play somebody likes. `tools/botbrain_blind.py` asks that: a person
sees pairs of short clips, each through one player's own eyes, and says which one he likes more,
without knowing who plays. The answers then say which bots are liked more, how they stand
against people, and which measured habits go along with being liked.

Every step can be stopped and started again; it goes on where it stopped.

```sh
python3 tools/botbrain_blind.py build reader clips client   # once
python3 tools/botbrain_blind.py new ~/BotBrainData/blind/spring
# fill in ~/BotBrainData/blind/spring/test.json
python3 tools/botbrain_blind.py record  ~/BotBrainData/blind/spring
python3 tools/botbrain_blind.py pick    ~/BotBrainData/blind/spring
python3 tools/botbrain_blind.py film    ~/BotBrainData/blind/spring
python3 tools/botbrain_blind.py check   ~/BotBrainData/blind/spring
python3 tools/botbrain_blind.py replace ~/BotBrainData/blind/spring   # only if a clip is faulty, then check again
python3 tools/botbrain_blind.py serve   ~/BotBrainData/blind/spring --open
python3 tools/botbrain_blind.py analyze ~/BotBrainData/blind/spring
```

`serve` needs only Python; the steps from `record` to `replace` and `analyze` need numpy. The
page and the analysis run anywhere, but `record`, `film` and `check` need macOS. The default
test takes about 2.5 GB for its clips, beside the recordings.

## Settings

`test.json` describes one test. Paths may begin with `~` and are otherwise taken from the folder
of the test.

```json
{
  "map": "de_dust2",
  "server": "~/servers/measure",
  "measures": ["view_twitch_bursts", "view_off_way", "go_stop_go"],
  "sources": [
    {"name": "old", "kind": "bot", "policy": "old.bbmodel", "settings": {"bot_type": "bbot"}},
    {"name": "new", "kind": "bot", "policy": "new.bbmodel", "looks": "new.bbintent",
     "settings": {"bot_type": "bbot", "bot_brain_looks": "2"}},
    {"name": "people", "kind": "person", "recordings": ["~/recordings/de_dust2"]}
  ]
}
```

| Setting | Meaning |
| --- | --- |
| `sources` | 2 to 6 of them; take 2 or 3, as each more leaves fewer answers for every comparison |
| of a bot | `settings` for the console, `policy`, `looks`, `library` (game module) and `server`, if it differs |
| of a person | `recordings`: HLTV recordings of protocol 48 on this map, files or folders (not the folders in them); `update_ms`: the least and the most time between two updates, see [recordings](#recordings) |
| `server` | a server folder as for [measuring bots](bot-brain.md#measuring-bots); it is cloned, not changed |
| `bsp` | the map, if it is not in the server folder |
| `measures` | what you expect to matter, named before the start; `pick --measures` lists all |
| `pairs`, `block`, `repeats` | 24, 8 and 4: see [length](#length). `pairs` and `block` are multiples of 4; the last block may be shorter |
| `repeat_gap` | how many pairs lie between a pair and its repeat at least (8) |
| `clip_seconds` | 20 |
| `games` | `count` (4), `minutes` (12), `bots` (10, 12, 14, 16 in turn), `settings` for all, `recorder_fps` (19.5, from 5 to 30), `spectator_view` (true) |
| `ports` | `page` (8765), `games` and `recorders` |

`analyze FOLDER --power` says what a test with these settings can find. Ask it before you record
anything.

## Recordings

**Of people.** Nobody is shown twice, and many are seen too shortly or match no bot. The default
plan needs 20 people at the end. 16 recordings with 800 players were enough for it; five with 64
players were not enough for half of it. `pick` leaves out and counts recordings of another map
or protocol and those that cannot be read, as is common for ones cut short.

Bots' games are updated about every 62 ms. Many public servers record every 10 to 16 ms, others
every 50 to 70. This rhythm is the one trace of the source that is not play, and `recorder_fps`
cannot bring the bots' below about 31 ms. So take people's recordings with a rhythm near the
bots'. `pick` says how many recordings of each source have which, and `"update_ms": [50, 75]`
leaves the others out.

**Of bots that have played already**, for example in an earlier test: put the recordings into
`sealed/games` as `<source>-0.dem`, `<source>-1.dem` and so on. `pick` takes whatever is there.
If `record` shall play the other sources, put a file `<source>-0.json` with `{}` beside each, or
it plays them anew.

## Length

The first person to take such a test needed 50 s to decide and two minutes a pair with looking
again and notes, and stopped after 30 of 54 pairs, when only 2 of 6 repeats had come. The
default is therefore 24 pairs and 4 repeats, about an hour. They come in blocks of 8. Each block
has all pairings, both teams, calm moments and fights, and either side, as evenly as can be.
After a block, at 8, 18 and 28, the page says that this is a good place to stop. Repeats come in
the second and third block with their sides swapped.

What 24 pairs of three sources find in 8 of 10 tests is large: one source liked over the two
others in 83 of 100 pairs, one of two given sources in 86, people over bots in 83. With two
sources it is 75. With 48 pairs it is 75, 79 and 75 for three sources and 68 for two. "Not
enough to tell" is therefore the usual result for bots that differ little, and does not say that
they are equal.

Decide before the start how many blocks count. Looking at the result after each block and going
on until it says something finds something too often.

## Steps

**build** puts the programs into `build/botbrain-blind`. `reader` turns recordings into rows,
with the project's demo parser and `reader/parser.patch`. `clips` encodes and examines pictures.
`client` is a git worktree of this checkout's last commit with `film/client.patch`, which lets
the client show a recording frame by frame from one player's eyes; the game itself stays as it
is. It takes as long as a whole build, and needs the same tools and downloads. If a patch no
longer fits after a change of the engine, `build` names the files. An older client films as
well, so the worktree is only made anew after `git worktree remove --force
build/botbrain-blind/client`.

**record** plays the bots' games at normal speed, two at a time, each with an HLTV proxy beside
it, and waits while somebody plays on this Mac or less than 30 % of the memory is free.
`spectator/view.cpp` stands in front of the game module: without it a spectator sees people's
weapon kick but not bots', and bots move on an even clock, which people on a network do not.
Only what spectators are sent changes. `record` compiles it for each source with `clang++` from
Apple's command line tools. `--dry-run` lists the games and all that is missing for them.

Each source plays from its own copy of the server folder. If a model, a setting or a file of the
server that bots go by (its modules, `botbrain/`, the map's files, `BotProfile.db`) changes later, the copy is made anew, but games that were played before are not mixed
with new ones: `record` names them and stops. Move them away, or give the source another name.

**pick** finds all moments that a clip can show: one player in one round, alive all the time. It
leaves out idle people, cheats and gaps in the recording, and draws pairs at random. The two of
a pair match in situation, team, time in the round, number of living players and, if possible,
class of weapon. Nobody and no moment comes twice. Only these numbers count, never what a moment
looks like. It also draws two spare pairs for each pairing. At the end other code checks the
choice against the recordings. Each `pick` draws anew. Once clips are filmed it stops, unless
`--again` tells it to draw new pairs and delete those clips.

**film** runs the client hidden, by [playtest](playtest.md), and needs what that needs: the game
data and a running Steam. `--dry-run` says how much there is to do.

**check** compares each clip with its recording: the right player, moment and view, pictures
that move as the log says, no stalls, no dates or names in the file. It writes what the
recording and not the player does (`controls.json`) and makes all files equally long. It looks
only at clips that are new or changed; `--again` looks at all. `--sheets 4` draws pictures of a
few clips to look at; `--by-source` compares the recordings of the sources. Run it once more
after `replace`.

**serve** shows the page on `127.0.0.1` alone, and only if all clips are there and of one make.
`serve --trial` is for trying it: its answers go to `trial/` and never count. Another person
gets a session of his own with `--session NAME`. After the first answer nothing changes the
pairs any more: make a new test instead. Folders named with `--answers` count too: `serve` notes
them in `answers-elsewhere.json`.

**analyze** reports on the answered pairs; `--pairs-until 18` on the first 18 that were shown.

## What stays sealed

All that tells who plays is in `sealed/` of the test's folder. The page never opens it. It gets
numbers, random ids and the places to stop; the clips have one size, no dates and no names.
`pick`, `film`, `check` and `replace` name clips by their ids only, and `film` names only those
that failed, as it films the clips of a recording one after another. The pairs come from a
random seed that is made by `pick` and stands in the key alone, so neither the settings nor
another test tell anything of them. If you answer yourself, do not look into `sealed/` before
you are done.

The report drops everything about pairs without an answer when it reads the key, so it cannot
tell of them in its text, its JSON or its list of marked moments, and says only how many there
are. A pair and its repeat show the same clips, so whoever has read a report knows the sources
of repeats still to come. Do not show the report to a person who will go on.

The file sizes hide little from somebody who takes the files apart: the sizes of single pictures
are still in them.

Answers are only ever added to `answers/<session>.jsonl`. A changed answer is a new line; the
last choice counts.

## Reading the report

- **How much the sources are liked** is the main question, with the comparisons of two sources
  below it. The percentages are the share of pairs that a source would win, a tie as half.
- **Measures named before the start** are tested apart from all others, over all pairs, for
  people against bots and for bots against bots. The last is the hardest test, as over all pairs
  a measure may only mark the source. All other measures are ideas for a next test.
- **Could it be the recording?** Sources can differ in how often their recordings are updated.
  If the clip with longer times between updates is liked more or less, the choice may not be
  about the play.
- **How steady**: repeats that got the same answer. Four cannot tell much. Repeats count only
  here; their marks and notes are listed with the others.
- With answers at random about one report in five claims something somewhere, and one in ten in
  the main questions (400 made-up tests of the default plan).

The first test, of 2026-12-28, kept its key beside the pairs and did not say who is a bot.
`analyze` reads it with `--bots NAME ...`, and `--chosen MEASURE ...` for measures that were
named beforehand. The README in its folder says something about pairs that are not answered yet:
do not read it if you will answer them, and do not quote it to somebody who will.

## Limits

- Between two updates of a recording, 0.06 s for bots and 0.01 to 0.07 s for people, the view
  goes in a straight line. Twitches that are faster are smoothed away. This is as much for
  people as for bots only if their recordings have the same rhythm. That a bot's aim is liked
  here does not say that it looks good in the game.
- One person's taste, on one map, with people from the recordings at hand.
- People are told apart by their accounts or, where the server does not pass them on, by their
  names. Somebody with two names can come twice.
