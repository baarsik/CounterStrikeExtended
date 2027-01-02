# Extended features and the server's feature file

Some features of the CounterStrikeExtended client can affect play or need data from the server. The server decides
which of them its players may use. A server that knows nothing about them plays as before.

| Feature | What it does | CounterStrikeExtended server and hosted games | Module |
| --- | --- | --- | --- |
| [`soft_smoke`](#soft-smoke) | Smoke grenades fade out at walls and floors instead of ending in a hard edge | Allowed | Off until you choose |
| [`volumetric_fog`](#volumetric-fog) | Fog takes its light from the sun and sky of the map | Allowed | Off until you choose |
| [`ambient_occlusion`](#ambient-occlusion) | Corners and the places where things touch get a soft shade | Allowed | Off until you choose |
| [`bloom`](#bloom) | Lamps get a gentle glow. [It can show or hide players beside a lamp](#players-beside-a-lamp) | Allowed | Off until you choose |

The file also decides [whether there is fog](#fog), and which.

## For server operators

### The file

One file, `cse_features.json`, decides everything. The server creates it at the first map start.

| Server | Folder |
| --- | --- |
| [ReHLDS](https://github.com/rehlds/ReHLDS) with Metamod, AMX Mod X and the `csextended` module | `addons/amxmodx/configs/` |
| The CounterStrikeExtended server | `cstrike/` or `czero/` |
| A game you host from the macOS app | `~/Library/Application Support/CounterStrikeExtended/cstrike/` |
| A game you host from the Windows app | `%LOCALAPPDATA%\CounterStrikeExtended\cstrike\` |

**The module requires ReHLDS.** It does not run on Valve's HLDS or on the CounterStrikeExtended server. See
[installing the module](extended-stats.md#requirements).

```json
{
  // "default", "off", "allow" or "require"
  "features": {
    "soft_smoke":        "allow",
    "volumetric_fog":    "require",
    "ambient_occlusion": "allow",
    "bloom":             "off"
  },

  "fog": {
    "show": "on",
    "kind": "matched",
    "color": [200, 190, 170],
    "density": 0.0005
  },

  "maps": {
    "cs_italy": { "fog": { "density": 0.0008 } },
    "aim_*":    { "features": { "volumetric_fog": "off" }, "fog": { "show": "off" } }
  }
}
```

### Features

| Value | Meaning |
| --- | --- |
| `"default"` | The CounterStrikeExtended server and hosted games: the built-in choice, which is "allow" for every feature. The module: off. |
| `"off"` | Nobody uses the feature. |
| `"allow"` | Each player decides. |
| `"require"` | Every player uses it, whatever their own setting is. |

**While anything is required, only players with CounterStrikeExtended can join.** Others are refused with a message that
says where to get it. Players with a version that is too old are asked to update. Bots, HLTV and the host of a hosted
game are never refused.

If only some maps require a feature, stock players can join on the other maps. They are removed when a map that requires
it starts.

### Fog

`show` decides whether there is fog. The feature `volumetric_fog` decides whether players may see it as volumetric fog
instead of the game's own flat fog.

| `show` | Meaning |
| --- | --- |
| `"map"` | The map's own fog, if it has any. No stock map does. This is the default. Volumetric fog is then always matched. |
| `"on"` | The fog from this file, for everybody. |
| `"off"` | No fog, not even the map's own. |

**To force fog on everybody you need both `"show": "on"` and `"volumetric_fog": "require"`.** Without `"require"` stock
players can join and turn the fog off with `gl_fog 0`, while CounterStrikeExtended players cannot, which gives stock
players an advantage. Without `"show": "on"` a map that has no fog stays clear.

| Setup | CounterStrikeExtended players | Stock players |
| --- | --- | --- |
| `"on"`, feature off | flat fog, cannot turn it off | flat fog, can turn it off |
| `"on"`, feature allowed | volumetric or flat fog, cannot turn it off | flat fog, can turn it off |
| `"on"`, feature required | volumetric fog, cannot turn it off | refused |
| `"map"` with fog, feature off | flat fog, can turn it off | flat fog, can turn it off |
| `"map"` with fog, feature allowed | matched or flat fog, can turn it off | flat fog, can turn it off |
| `"map"` with fog, feature required | matched fog, cannot turn it off | refused |
| `"off"`, or a map without fog | no fog | no fog, but refused if the feature is required |

There are two kinds of volumetric fog:

| | `"matched"` | `"free"` |
| --- | --- | --- |
| Look | Close to flat fog, warmer in the sun and cooler in the shade. No light beams. | Light beams under roofs, bridges and arches, haze in the sky, fog near the ground. |
| Distant players | About as visible as in flat fog. In front of the sky up to a quarter less. | More or less visible in sun, shade and at height. |
| Players without the feature | Get flat fog of the same density and see about the same. | Get a denser and darker flat fog, and usually see distant players better. |
| Meant for | Normal play, and competitive play together with `"require"`. | Atmosphere, or servers that require it. |

| Value | For kind | Limits | Default |
| --- | --- | --- | --- |
| `kind` | | `"matched"` or `"free"` | `"matched"` |
| `color` | both | three numbers, 0 to 255 | `[200, 190, 170]` |
| `density` | matched | 0 to 0.01 | 0.0005 |
| `density` | free | 0 to 0.001 | 0.0004 |
| `light`, `sky_color`, `sky_brightness`, `tint` | matched | 0 to 20, 100, 35, 100 | 15, 90, 15, 100 |
| `base` | free | `"spawns"`, or -4096 to 4096 | `"spawns"` |
| `falloff` | free | 0 to 4096 | 500 |
| `sun` | free | 0 to 400 | 300 |
| `sun_angle` | both | `[yaw, pitch]`, whole degrees, -360 to 360 and -90 to 90 | from the map |

Of free fog `color` sets only the brightness. Its hue comes from the sunlight of the map, so blue and red of the same
brightness look alike. Players who see the flat replacement get the hue of `color`, darker.

`light`, `sky_color`, `sky_brightness`, `tint` and `sun` are percentages. `light` is how much sun and shade may change
the brightness of the fog, and `sun` how strongly the sun lights it. `base` is the height above which the fog gets
thinner, `"spawns"` that of the feet at the player spawns, and `falloff` how fast: 0 keeps the same density everywhere.
`sun_angle` is the way the light travels, so a pitch of -90 is straight down. If a map writes the pitch
as 270 to 360, subtract 360: 330 becomes -30.

If the kind is free and the feature only allowed, the server log says once per map that players without the feature see
more.

### Single maps

Only one entry of `maps` applies: the exact name, otherwise the longest one that fits. A `*` may stand at the end. Upper
and lower case do not matter. The entry changes only the values it names. The rest comes from the top of the file.

### Changes and mistakes

- The server reads the file at every map start. The choice then stays until the next map.
- The server never rewrites an existing file, so your comments stay. If an update brings a new feature, the log names it
  once and shows the line to add.
- After a mistake the last version that worked stays in use until the server restarts. The log gives file, line and
  column. If no version has worked yet, nothing is allowed or required and maps keep their own fog.
- An unknown name is reported and ignored. An unknown *required* feature is a mistake.
- Comments and a comma after the last entry are fine.

The module writes to the AMXX log, the CounterStrikeExtended server to its console. The server command
`cse_feature_list` shows every feature, its state, and where that comes from.

`amxx modules` must show `csextended` as `running`. On a server without ReHLDS it shows `newer`, and the server console
and the AMXX log say `csextended requires ReHLDS and is not running`.

### What players receive

The server sends its choice to every CounterStrikeExtended client that joins, before the client loads the map. Other
clients are sent nothing extra, and `serverinfo` stays as it is. If nothing is allowed and there is no fog, nobody is
sent anything.

An HLTV proxy gets the choice in its own copy of `serverinfo`, as the keys `cse` and `csefog`, and passes them on to its
viewers. Do not set these keys yourself. That copy may have 215 characters. If there is no room, the fog is left out
first, then everything, and a message says so.

Through HLTV and in demos the viewer's own settings decide, even for a required feature.

## Soft smoke

The game draws a smoke grenade as flat pictures, which end in a straight line where they meet a wall. With `soft_smoke`
each of them has thickness and fades out in front of the surface. The cloud also has gentle folds, at most 12 % darker
than the usual grey and never brighter. Position, size and timing of the smoke stay the same.

Rain, snow, grass and splashes in and around a cloud are about as visible as with the usual smoke: those in front of it
stay clear, those inside it fade, and those behind it are hidden. Near a cloud and inside it rain and blown mist can be
somewhat fainter, because soft smoke hides more there.

Without fog soft smoke is always grey. If the game folder has its own `sprites/gas_puff_01.spr` with other colors, the
player sees the usual smoke with those pictures, even if the server requires soft smoke.

Inside fog the cloud takes on the color of the fog, but hides as much as without it.

**Fairness.** Through the whole cloud soft smoke hides practically the same as the usual smoke. At the edge of the cloud
and from inside it hides clearly more. In a few views it is clearer: in calculated views from random places 1.5 % showed
more than 2 % more of the background, in the worst case about 40 %. Those are mostly players beside the cloud whom a
tilted flat picture happened to cover, and whom the usual smoke shows too when you turn toward them. With `"allow"` both
kinds of smoke meet on one server. Use `"require"` or `"off"` if everybody has to see the same.

**Renderers.** Metal, Direct3D 12 and Vulkan draw soft smoke; OpenGL does not. On Vulkan it needs 4x antialiasing, the
default, or none. A graphics card without 4x uses another number of samples. Start the game with `-nomsaa` there to turn
antialiasing off. Without soft smoke a player sees the usual smoke. A server that requires it cannot be joined then, and
the message says what to change.

**HLTV and demos.** Soft smoke works in both, and the viewer's own setting decides. HLTV viewers need a server that
allows or requires it. Overview pictures always show the usual smoke.

**Effect quality** in Options > Video, or `cl_effect_quality`, makes the smoke cheaper for slow graphics cards: `1` is
High, the default, and `0` is Low. Low hides nearly the same. Single points can differ, mostly on thin things far away
such as fences. A change applies at once. The option counts for volumetric fog, ambient occlusion, bloom and "Smooth
colors and light" too, and is hidden only if the renderer can draw none of them.

## Volumetric fog

The game's own fog has one color and gets denser with distance. With `volumetric_fog` it takes its light from the sun
and sky of the map. [Fog](#fog) describes the two kinds, matched and free, and how to set them up. Players without the
feature see the game's own flat fog. It works through HLTV and in demos too, where the viewer's own setting decides.

**Fairness.** Matched fog hides nearly the same as flat fog of the same density: in calculated pictures distant players
in front of a wall were 0.81 to 1.07 times as visible, and in front of the sky down to 0.75 times. Free fog is
different. At the default density a distant player was typically 0.86 times as visible as for players without the
feature, and one in ten only about half as visible. The extremes were 0.29 and 1.44 times. These numbers are the same at
Low and High. Use `"require"` with free fog if everybody has to see the same.

**Radar.** While fog cannot be turned off, the radar of CounterStrikeExtended does not mark an enemy or an objective of
which less than 5 % is visible through the fog. That also holds for players who see flat fog, but not for eyes under
water, which see the fog of the water instead.

**When a player sees something else**

- Metal, Direct3D 12 and Vulkan draw volumetric fog with any antialiasing. OpenGL does not.
- OpenGL shows matched fog as flat fog, even if the feature is required.
- OpenGL shows free fog as a denser and darker flat fog. If the server requires the feature, a map with free fog cannot
  be joined with OpenGL, and the message says to choose another renderer.
- Matched fog is flat until the light of the map has been worked out, at most a few seconds after the map starts.
- Free fog can make the map load longer instead. After 10 seconds the game starts with the flat replacement and changes to
  free fog when it is ready.
- If the light of a map cannot be worked out, or the graphics card runs out of memory, the fog stays flat for that map
  and the console says so. If this happens during the map, nobody has to leave.
- If the graphics card cannot prepare volumetric fog while a player joins or the map changes, the fog is flat as with
  OpenGL. A map with free fog cannot be joined then if the server requires the feature.
- Maps without a usable sun, such as cs_office, cs_backalley, cs_estate and de_prodigy, have fog without sunlight and
  beams. `sun_angle` gives them a sun.
- Overview pictures and `envmap` show flat fog.
- In single-player, and through HLTV if the fog was left out of `serverinfo`, a map's own fog is flat.

Fog that can be turned off also stops in waist-deep water, as in the game. Fog that cannot be turned off stays there.

**Memory and loading.** On maps with fog the feature needs about 24 MB of graphics memory at High and 9 MB at Low. The
sun and sky of the map take up to 2 MB more, or up to 13 MB with free fog at High. Working them out takes up to 1.1
seconds for matched and up to 5 seconds for free fog on one core of an Apple M5 Max. The game uses up to eight cores and
needed at most 0.7 seconds there, so only free fog on a slow processor can take noticeably longer to load. Without fog
nothing is worked out and no memory is used.

**Time.** What the graphics chip of an Apple M5 Max needs more for each picture than with flat fog, with Metal at the
full clock of the chip, in two views of de_airstrip in free fog and with the other effects on. Matched fog takes about
the same time.

| Size | Antialiasing | Time at Low | Time at High |
| --- | --- | --- | --- |
| 1920x1080 | 4x | 0.23 to 0.27 ms | 0.40 to 0.46 ms |
| 1920x1080 | none | 0.23 to 0.28 ms | 0.34 to 0.45 ms |
| 3840x2160 | 4x | 0.74 ms | 0.74 to 0.81 ms |
| 3840x2160 | none | 0.70 to 0.75 ms | 0.78 ms |

Weaker graphics cards need more time, which has not been measured.

**Effect quality** makes the fog cheaper as well, but at 3840x2160 only a little. With Low the edges between light and
shade are coarser, above all in free fog, and faint light on dark ceilings can still shift slightly while you move. A
change applies at once, except for the detail of the sunlight in free fog, which changes with the next map.

## Ambient occlusion

The light of a map has broad shadows, but hardly any fine shade where things touch, so crates seem to float and corners
look flat. With `ambient_occlusion` walls, floors, crates, doors and window frames get a soft shade within 40 units of
each other, on every map. Beside the edge of a wall and a floor a surface loses about 15 % of its brightness, in a
corner where three surfaces meet about 25 %, and nowhere more than 35 %. The strength is fixed, for players and for
servers.

The effect is subtle. Even beside a picture without it, you have to look at corners, steps and the places where walls
meet floors or ceilings, and most players will probably not notice it while they play. Six pictures of stock maps, taken
where the shade is among the clearest, got 0.4 to 1.4 % darker as a whole, and the places with the deepest shade lost 25
to 41 of the 255 levels of brightness. A stronger effect would change too much about who is easy to see.

**What gets no shade**

- Players, hostages, weapons, dropped items and everything else made of models neither get nor cast any. The round
  shadow under players is something else: the game has always had it, and `cl_shadows` turns it off. With ambient
  occlusion it can look fuller, because all solid objects of the map are then drawn before the players and cannot cover
  the shadow.
- Fences, glass, water, sky, sprites and smoke stay as they are, with one exception: water that a map has as an object
  of its own (`func_water`) and that is not see-through gives and gets shade like a floor. Its shore then has a faint
  shade.
- Surfaces more than 2000 units away. The shade fades from 1000 units on.
- What the screen does not show casts none. At the edge of the screen the shade can therefore change while you turn.
- Up close and through a zoom the shade reaches less far than 40 units, and very thin things far away can miss it.
- The spectator's inset picture, overview pictures, `envmap` and views under water have none.

Lamps and walls in the sun get the shade too, because a map does not tell where its light comes from. In fog the shade
gets weaker with distance, as the wall behind it does.

**Fairness.** The shade is calculated and drawn before any player. So it never changes a player, never draws an outline,
and never gives away one who is hidden. But the wall behind a player can get darker. A figure that is darker than what
is behind it then stands out a little less, and one that is brighter a little more. So the same player can gain in front
of one wall and lose in front of another.

This was calculated for 3600 figures in generated rooms that resemble the stock maps, for each case and with both effect
qualities. A level is one of the 255 steps of brightness on the screen. Contrast is how many levels a figure differs
from what lies right beside its outline, and from the ring around it. The numbers cover both. Below 8 levels a figure is
hard to see. The last column gives the share of such figures without and with the shade, first beside the outline, then
against the ring, for the effect quality with more of them.

| Case | Contrast without the shade | Average change | Largest changes | Figures hard to see, without and with the shade |
| --- | --- | --- | --- | --- |
| Standing anywhere | 31 to 33 levels | -0.2 to 0 | -5.8 and +3.9 | 7.3 and 7.1 %; 18.8 and 19.3 % |
| Standing in a corner | 31 levels | -0.7 to -0.6 | -8.6 and +4.4 | 10.5 and 10.3 %; 18.0 and 18.4 % |
| Crouching in a corner | 28 levels | -0.8 to -0.6 | -7.8 and +4.9 | 12.7 and 12.7 %; 19.5 and 20.5 % |
| Far away in a corner, through a zoom | 30 to 31 levels | -0.6 to -0.5 | -8.8 and +3.7 | 11.6 and 11.4 %; 17.7 and 18.5 % |
| Crouching in a corner, highest gamma and brightness | 42 levels | -1.8 to -1.5 | -11.9 and +8.8 | 2.5 and 2.0 %; 12.1 and 12.6 % |

These shares are a balance. Against the ring, 0.6 to 1.7 % of the figures become hard to see, depending on the case, and
others stop being so. Most of them were close to 8 levels before: at most 0.9 % fall from 8 or more to below 7.2.

The same was measured in the running game, with 8604 figures of the real player models on 12 stock maps:

| Case | Contrast without the shade | Average change | Largest changes | Figures hard to see, without and with the shade |
| --- | --- | --- | --- | --- |
| Standing anywhere | 34 to 38 levels | -0.4 to -0.3 | -7.4 and +3.2 | 8.0 and 8.1 %; 12.6 and 13.0 % |
| Standing in a corner | 36 to 38 levels | -0.8 to -0.6 | -9.7 and +2.0 | 5.9 and 6.2 %; 8.7 and 9.2 % |
| Crouching in a corner | 35 to 37 levels | -0.8 to -0.7 | -11.1 and +2.9 | 6.6 and 7.0 %; 9.6 and 9.8 % |
| Far away in a corner, through a zoom | 35 to 36 levels | -0.6 to -0.5 | -10.3 and +1.7 | 7.2 and 7.3 %; 10.3 and 10.5 % |
| All four, highest gamma and brightness | 46 to 52 levels | -1.3 to -0.6 | -12.3 and +3.5 | at most 0.2 and 0.3 %; at most 3.6 and 3.8 % |

The largest change at the usual setting, -11.1 levels, was a figure crouching in a corner of de_vertigo. It went from
90.7 to 79.6 levels and stayed easy to see. All figures stood still; moving players and human eyes were not part of
either measurement.

`"require"` is not recommended: it gains little fairness and keeps everybody without CounterStrikeExtended out. Use
`"off"` if everybody has to see exactly the same.

**Renderers.** Metal, Direct3D 12 and Vulkan draw ambient occlusion; OpenGL does not. As with [soft smoke](#soft-smoke),
Vulkan needs 4x antialiasing or none, and `-nomsaa` turns antialiasing off. A server that requires ambient occlusion
cannot be joined without it, and the message says what to change. If the graphics card fails to draw it during a map,
the shade stays off until the next map, the console says why, and nobody has to leave.

**HLTV and demos.** Ambient occlusion works in both, and the viewer's own setting decides. HLTV viewers need a server
that allows or requires it.

**Effect quality** makes the shade cheaper as well. Low is a little coarser and slightly weaker, and hides and shows
players about the same. A change applies at once.

**Time and memory.** Measured in five views on an Apple M5 Max with Metal. The time is what the graphics chip needs more
for each picture, and the memory is the median of what the graphics driver takes more.

| Size | Antialiasing | Time at Low | Time at High | Memory at Low | Memory at High |
| --- | --- | --- | --- | --- | --- |
| 1920x1080 | 4x | 0.12 to 0.16 ms | 0.20 to 0.24 ms | 5 MB | 7 MB |
| 1920x1080 | none | 0.06 to 0.09 ms | 0.13 to 0.16 ms | 13 MB | 16 MB |
| 3840x2160 | 4x | 0.44 to 0.72 ms | 0.57 to 0.86 ms | 5 MB | 7 MB |
| 3840x2160 | none | 0.18 to 0.25 ms | 0.21 to 0.32 ms | 39 MB | 41 MB |

Weaker graphics cards need more time, which has not been measured. If the game gets slow, choose Low, use less
antialiasing or turn the feature off. Maps where it is not in use need neither time nor memory.

## Bloom

A lamp in the game is a white patch with a hard edge. With `bloom` it gets a gentle, tight glow in its own color. The
strength is fixed, for players and for servers.

**What glows.** Only lamps, which the client finds in the map file when a map starts: surfaces whose texture is made as
a light or that the map lights fully, bright glass beside the sprite of a glow, and such sprites without a lamp. The
sky, a white wall in the sun, a muzzle flash, an explosion and a bright player never glow, however bright they are. A
lamp that is switched off, broken or gone does not glow, and one that moves takes its glow along. A map without lamps
looks as before. The client finds lamps in all 25 stock maps, from 2 in de_survivor to 350 bright surfaces in cs_siege.

A player, a wall, a door or your own weapon in front of a lamp takes its share of the glow away, so nobody can be seen
through a wall by it. Fog weakens the glow. While you are blinded, the white covers the glow as everything else.

**Smoke.** Smoke takes the glow away long before it hides the lamp: smoke that covers a tenth of what is behind it
leaves nothing of the glow. So bloom does not bring back a lamp that smoke hides, and does not show who walks in front
of that lamp. In smoke thinner than that the glow gets weaker little by little, the thicker the smoke, and never
stronger. There a figure before a lamp can still stand out more than without bloom, by up to about 6 of the 255 steps of
brightness in soft smoke and 15 in the usual smoke, but everything is easy to see through smoke that thin anyway.

### Players beside a lamp

The glow lies over the finished picture, so it also reaches a player who stands beside a lamp or in front of the wall
next to it. That can change how easy this player is to see:

- **Easier:** a dark figure beside a lamp can stand out more. In calculated pictures it was up to 2.9 times as easy to
  see, and up to 11.3 of the 255 steps of brightness.
- **Harder:** other figures beside a lamp stand out less, because the glow makes them and the wall behind them more
  alike.
- In pictures of real games with bots the change is small. In one check, 7 of 291 figures became more than 1.10 times
  as easy to see, the most 1.51 times; in another one, with 171 figures in or beside a glow, none did.

Bloom does not look where players are to prevent this. Whoever turns it on therefore sees a few places differently from
the others. The CounterStrikeExtended server and hosted games allow it all the same, because the look counts more there
and each player can turn it off. The module allows it only if you choose so. To turn it off for everybody, or only on
some maps, change `cse_features.json`:

```json
{
  "features": { "bloom": "allow" },
  "maps": { "cs_office": { "features": { "bloom": "off" } } }
}
```

- `"allow"` suits servers where the look counts more than equal pictures.
- `"off"` gives everybody the picture without a glow. Choose it for competitive play.
- `"require"` gives everybody the same picture, but keeps out players without CounterStrikeExtended, with OpenGL, and
  on Vulkan with an antialiasing that bloom cannot use.

### Good to know

- **Renderers.** Metal, Direct3D 12 and Vulkan draw bloom; OpenGL does not. As with [soft smoke](#soft-smoke), Vulkan
  needs 4x antialiasing or none, and `-nomsaa` turns antialiasing off. If the graphics card fails to draw it during a
  map, the glow stays off until the next map, the console says why, and nobody has to leave.
- **Effect quality.** There is no cheaper bloom, so Low leaves it out, at once. The line below the option then says
  "Only with high effect quality." If the server requires bloom, Low draws it as High does.
- **Views.** The player's view has the glow, also through a zoom, as a spectator, through HLTV and in demos. The
  spectator's inset picture, overview pictures, `envmap`, views under water and views with fewer than 64 rows or
  columns have none.
- **Night vision.** While it is on, there is no bloom, whatever its style, also for a spectator who sees through the
  eyes of a player with night vision.
- **HLTV and demos.** The viewer's own setting decides. HLTV viewers need a server that allows or requires bloom.
- **Time.** On an Apple M5 Max with 4x antialiasing the glow takes about 0.17 to 0.24 ms for a picture of 1920x1080 and
  0.7 to 0.95 ms at 3840x2160 in rooms with lamps of de_train, de_nuke and cs_office. A lamp right before your eyes that
  fills the view takes about 0.4 and 1.55 ms. Because of the limits below, no map can ask for much more than about 1.3
  and 4 ms; these two numbers are estimates from test scenes. The processor takes 0.2 ms for the 350 lamps of a stock
  map if all of them are in view, and less than 1 ms for any map. Slower graphics cards and processors have not been
  measured.
- **With ambient occlusion.** Shade makes a recessed lamp a little darker, so its glow gets weaker too. Of 97 lamps in
  six stock maps, 88 kept at least 80 % of their glow and the others 64 to 80 %.
- **Memory.** 9.3 MB of graphics memory for a view of 16:9, whatever its resolution. A wider one needs more: 12.5 MB for
  21:9, 18.6 MB for 32:9 and at most 32 MB. Maps where bloom is not in use need none.

**Limits of the look**

- Lamps that lie behind each other cost time even where nobody sees them. The nearest ones get their glow first, as
  long as all together take no more time than two and a half large lamps that fill the picture. The others lose theirs
  over 80 pictures and get it back in the same way. When the picture jumps to another place, such as to another player
  while you spectate, each lamp has the glow at once that it gets there. In 32 million calculated views of the 25 stock
  maps no lamp lost any glow; the most was two such lamps. Only on a map that has many large lamps close together, a few
  can still go dark at once when you walk right up to them.
- The client uses at most 1024 bright surfaces, 64 sprites and 3072 corners of a map, and of lamps close together that
  shine to the same side at most 12. It draws a round lamp with 8 corners. All stock maps stay below these limits.
- A lamp narrower than about 2 pixels has no glow. The glow grows from there and is complete from 3 pixels on, so lamps
  far away and thin tubes lose theirs.
- The glow fades while a lamp leaves the picture, and ends with it.
- A lamp that is slowly covered loses the last part of its glow in one step.
- The client knows the usual smoke by the pictures that the game draws it with. Smoke with other pictures, for example
  that of a server plugin, can leave more of the glow.
- A map can have a lamp that the client does not take for one, or a very bright surface that it does. No such surface
  is known in the stock maps.

## For plugin authors

| Native | What it does |
| --- | --- |
| `cse_set_feature` | Chooses one feature for this map. |
| `cse_set_fog` | Chooses the fog of this map. |
| `cse_feature_allowed` | Tells whether this map allows a feature, whoever decided it. |
| `cse_feature_required` | Tells whether this map requires a feature. |
| `cse_client_level` | Returns the extension level of a player's client, or 0 for other clients, bots and HLTV. |
| `cse_client_feature` | Returns the version of a feature that a player's client uses, or 0. |
| `cse_send` | Sends data of a feature to one player, or to everybody who uses it. |
| `cse_keep` | Does the same and keeps the data for players who join later on this map. |

A plugin's choice comes before the file.

```pawn
#include <amxmodx>
#include <csextended>

public plugin_init() {
    register_plugin("CSE Features Example", "1.0.0", "CounterStrikeExtended");

    new map[32];
    get_mapname(map, charsmax(map));
    if (equal(map, "de_", 3)) {
        cse_set_feature("soft_smoke", CseFeature_Allow);
        cse_set_fog(CseFogShow_On);
    }
}
```

Call `cse_set_feature` and `cse_set_fog` from `plugin_precache`, `plugin_init` or `plugin_cfg`. The module decides in
the first server frame of the map, or when the first player connects if that is earlier. After that both return false
and change nothing. The choices are forgotten when the map ends, so make them on every map.

`cse_feature_allowed` and `cse_feature_required` are still false before that moment. Afterward the answer is final for
the map. It is the server's choice only: the player may have turned an allowed feature off.

With `"show": "on"` or `CseFogShow_On` the module removes every `env_fog` entity and sends the game's fog message
itself. Plugins that look for that entity find none. To force fog on everybody, also require `volumetric_fog`.

The client reports its level and its features itself, so do not use `cse_client_level` or `cse_client_feature` as a
security check. `csextended.inc` documents the natives in full.

### Sending data of a feature

A feature can take data from the server while the map runs. None of the features above does so yet.

```pawn
public client_putinserver(id) {
    if (cse_client_feature(id, "some_feature") == 1) {
        new data[2] = {1, 200};
        cse_send(id, "some_feature", 1, data, sizeof(data));
    }
}
```

- **Who gets it.** Only players whose client uses exactly the version in the call. Each version has its own format, so a
  feature with two versions needs two calls. Bots, HLTV and other clients get nothing.
- **When it is known.** `cse_client_feature` is final from `client_putinserver` on. It is 0 for CounterStrikeExtended
  clients that are older than this function, even if they use the feature.
- **State.** Use `cse_keep` for what a late player needs too. It has 256 slots for each version, and each slot holds the
  last data it was given. Size 0 empties a slot. Everything is forgotten when the map ends. `cse_keep` works from
  `plugin_precache` on. What the map then does not allow is dropped.
- **Limits.** A message can have 16384 bytes, and 32 KB can wait for one player. Everything kept on a map shares 16384
  bytes, and each used slot costs 32 of them, so one slot holds at most 16352. Both functions return false when
  something does not fit.
- **Speed.** A player gets at most 8 KB a second, or a quarter of the player's `rate` if that is less, so that the game
  keeps the rest. At a `rate` of 20000 the largest message takes more than 3 seconds.

The data travels in the user message `CseExt`, which the module registers at every map start, after the messages of the
game and the plugins. If the server has no free message number, the AMXX log says so. `cse_client_feature` is then 0,
and the other two return false once the map has started. Allowing and requiring features still works. Do not register a
message with this name in a plugin: clients ignore it if its size is fixed.

When all message numbers are in use, ReHLDS refuses to register even a message that it knows. The module then gives the
game the number from before, so that the next map works. It cannot do that for a message that a plugin registers with
`engfunc(EngFunc_RegUserMsg, ...)`. Such a message is missing from the next map on.

## For players

Options > Video lists these features under **Depends on the server**. Each is **Off** or **If server allows**, which is
the default. During a game the line below shows what the current server does with it. The console names are
`cl_cse_<name>`: `cl_cse_soft_smoke`, `cl_cse_volumetric_fog`, `cl_cse_ambient_occlusion` and `cl_cse_bloom`. A change
applies from the next map or connection.

`cse_status` in the console shows every feature of this client, the version in use or the reason why it is off, and the
server's fog. On a server that can send data to features, it also shows how much has arrived on this map and what your
client has reported.

If a server requires something your client cannot do, the client leaves before the map loads and tells you why.

In single-player every feature follows your own setting, and maps keep their own flat fog.

Your client tells every server that it is CounterStrikeExtended. If your own `setinfo` values leave no room for that,
the largest are left out for this connection, and the console names them.

A server with a current `csextended` module also learns which of these features your client uses, and in which version.
The client reports that once, when it has loaded the map. Bloom counts as used even while a low effect quality leaves it
out, and volumetric fog even on a map without fog.