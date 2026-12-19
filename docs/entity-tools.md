# Entity tools

The `ent_*` commands let a server operator list, inspect, change and create
map entities on a running server. Use them to debug maps, test plugins or set
up scenes. They behave like the entity tools in Xash3D FWGS, with the
differences listed [below](#differences-from-xash3d-fwgs).

The tools run in the engine server. They work with every game DLL through the
existing engine and game interfaces, and they change no network, demo or save
format.

## Enabling the tools

| Cvar | Default | Description |
| --- | --- | --- |
| `sv_enttools_enable` | `0` | `1` enables the commands. While it is `0`, a player's `ent_*` command goes to the game DLL as before. |
| `sv_enttools_players` | `0` | `1` also lets connected players run the commands. The server console, rcon and the listen-server host never need it. |
| `sv_enttools_maxfire` | `5` | Most entities one `ent_fire` acts on when it selects by name or class. `0` or less does nothing; at most 1024. |

The three cvars cannot be set by a server the client connects to.

| Caller | `sv_enttools_enable 0` | `sv_enttools_enable 1` |
| --- | --- | --- |
| Server console, rcon, config files | Refused | Allowed |
| Listen-server host | Refused | Allowed |
| Connected player | Passed to the game DLL | Allowed only with `sv_enttools_players 1` |

A player can run the commands only after they have fully entered the game.
Allowed players can drive map logic with `use`, `touch` and `ent_create`.
With ReGameDLL's `mp_allow_point_servercommand 1`, that includes a
`point_servercommand` entity, which runs server console commands. Only allow
players you would give rcon.

Every command a player runs is written to the server log (`log on`) and, with
`developer 1`, to the server console:

```text
"Player<2><STEAM_0:1:1234><>" ran entity tool "ent_fire !cross kill"
```

Output to a player goes over the reliable channel. Long output stops with
`... output truncated` before it could overflow the channel and drop the player.

## Selecting entities

Every command that takes an entity accepts:

| Selector | Meaning |
| --- | --- |
| `37` | Entity index. `0` is the world. |
| `!37_2` | Index and serial number, as `ent_last_inst` reports them. Fails once the slot is reused by another entity. |
| `!cross` | The entity under the caller's crosshair, within 1000 units. Needs a player. Solid brush entities, entities that follow another and the caller are skipped. |
| `name` | The first entity with this targetname. `*` matches any run of characters, `?` one character, and `\` makes the next character literal. Matching ignores case. |

`ent_fire` with a name selects every entity whose targetname **or** classname
matches, up to `sv_enttools_maxfire`. Name matching starts after the player
slots. `ent_fire weapon_* rendermode 2` changes up to five weapons.

## Commands

### `ent_list [pattern]`

Lists entities, or those whose classname or targetname matches the pattern.
Each line shows the index, origin, the center of the bounding box (`borigin`)
and, when set, the class, global name, targetname, target and model:

```text
   97 origin: 448 2368 -92 borigin: 448 2368 -84, class: weapon_knife
```

### `ent_info <selector>`

Prints one entity's origin, angles, box center, class, names, model, health,
gravity, movetype, render settings, maximum speed, solid type, flags and spawn
flags.

### `ent_getvars <selector>`

Prints nothing. It stores the entity's targetname, index, `!index_serial`,
origin and classname in `ent_last_name`, `ent_last_num`, `ent_last_inst`,
`ent_last_origin` and `ent_last_class`, then runs the alias `ent_getvars_cb`
if it exists. A player's values are sent to the player's own console, so the
alias is defined on the client:

```text
alias ent_getvars_cb "echo $ent_last_class at $ent_last_origin"
```

Clients without these cvars print `Unknown command` for each of them.

### `ent_fire <selector> <action> [values]`

Applies one action to the selected entities and prints `entity <index>` for
each. `ent_fire 0 help` lists the actions.

| Action | Values | Effect |
| --- | --- | --- |
| `health`, `gravity` | `<value>` | Sets the field. |
| `movetype`, `solid` | `<number>` | Sets the field when the result is valid for the entity. |
| `rendermode` | `<0–5>` | Render mode. |
| `renderfx` | `<0–20>` | Render effect. |
| `renderamt` | `<0–255>` | Render amount. |
| `rendercolor` | `<r g b>` | Render color, each 0–255. |
| `hullmin`, `hullmax` | `<x y z>` | Bounding box corner. |
| `angles` | `[pitch] [yaw] [roll]` | Angles; missing values become 0. |
| `rename`, `settarget` | `[name]` | Targetname or target; no value clears it. |
| `setmodel` | `<model>` | Sets a model the map has already precached. |
| `set` | `<key> <value>` | Passes a keyvalue to the game DLL. |
| `touch`, `use` | `[entity]` | Touches or uses the target with the given entity, by default the caller. |
| `movehere` | — | Moves the target 100 units in front of the caller and 25 units up. |
| `drop2floor` | — | Drops the target to the floor below it. |
| `moveup` | `[up] [forward]` | Moves the target up (25 units by default) and forward along the caller's view. |
| `becomeowner`, `becomeenemy`, `becomeaiment` | `[entity]` | Sets the target's owner, enemy or aim entity to the given entity, by default the caller. |
| `setflag`, `clearflag` | `<bit 0–31>` | Sets or clears a bit of `flags`. |
| `setspawnflag`, `clearspawnflag` | `<bit 0–31>` | Sets or clears a bit of `spawnflags`. |
| `kill` | — | Removes the target at the end of the frame. Server operator only. |
| `help` | — | Lists the actions. |

Vectors are three values (`rendercolor 255 0 0`) or one quoted value
(`rendercolor "255 0 0"`). Where an action has a default of "the caller", the
server console must name an entity.

### `ent_create <classname> [key value ...] [| key value ...]`

Creates an entity of a class the game DLL provides. Keyvalues before `|` are
set before the entity spawns, those after `|` once it has spawned. A player's
entity starts 100 units in front of them and 25 units up; the server console
must give an `origin`. The new entity drops to the floor, thinks once and
drops again.

Without a `targetname` keyvalue the entity is named after the caller, such as
`player_2_e97` or `console_0_e97`, and the `ent_last_*` values and
`ent_getvars_cb` are sent as for `ent_getvars`.

```text
ent_create weapon_ak47
ent_create env_sprite origin "0 0 64" model sprites/glow01.spr | renderamt 120
```

## Safety rules

Bad input must not crash or exploit the server, whoever sends it:

- `ent_create` accepts only lowercase class names of letters, digits and
  underscores, and only classes exported by the game DLL itself. Functions of
  other libraries the game DLL loads cannot be called. `worldspawn` and
  `player` cannot be created.
- A command keeps at least 64 entity slots free, so creating entities never
  runs the server out of slots.
- Precaching a model, sound or other resource while the map runs, which stops
  the server, is refused while a tool command runs. The command fails instead,
  and a created entity is removed.
- After an action the entity must have a precached model, a movetype and solid
  type the engine can simulate, finite coordinates within the map limits and a
  valid bounding box. Otherwise the change is undone and reported.
- The engine's own flags (client, fake client, proxy and pending removal) cannot
  be set or cleared, whether by `setflag`, `clearflag` or a `flags` keyvalue.
- `kill` is limited to the server console, rcon and the listen-server host. It
  refuses the world, player slots and items a player carries. It removes the
  entity without the game's own cleanup, so game code that still points to the
  entity can fail later: in Counter-Strike, do not kill spawn points or
  hostages on a live server.
- Numbers must be finite and within the field's range; keys and values must be
  shorter than 256 characters.
- Values sent to a player's console are stripped of quotes, semicolons and
  control characters.

## Differences from Xash3D FWGS

- The server console, rcon and the listen-server host can run the commands.
  Connected players need `sv_enttools_players 1`.
- `kill` is added, for the server operator only.
- The input checks and undo described above are added, and error messages differ.
- Vectors can be given as one quoted value.
- `sv_enttools_maxfire` is not archived.

## Tests

The selection, matching, action table, value parsing, state rules, access
rules and output limits are checked by `tests/native/entity_tools`:

```sh
cmake -S tests/native/entity_tools -B build/entity-tools -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/entity-tools
ctest --test-dir build/entity-tools --output-on-failure
```

`tests/native/game_dispatch` checks that `ent_create` resolves only classes
exported by the game DLL.
