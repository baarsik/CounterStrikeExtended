# Extended features and the server's feature file

Some features of the CounterStrikeExtended client can affect play or need data from the server. The server decides
which of them its players may use. A server that knows nothing about them plays as before.

| Feature | What it does | CounterStrikeExtended server and hosted games | Module |
| --- | --- | --- | --- |
| [`soft_smoke`](#soft-smoke) | Smoke grenades fade out at walls and floors instead of ending in a hard edge | Allowed | Off until you choose |

The file also sets fog. For now everybody sees it as the game's own flat fog.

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
    "soft_smoke": "allow"
  },

  "fog": {
    "show": "on",
    "color": [200, 190, 170],
    "density": 0.0005
  },

  "maps": {
    "cs_italy": { "fog": { "density": 0.0008 } },
    "aim_*":    { "features": { "soft_smoke": "off" }, "fog": { "show": "off" } }
  }
}
```

### Features

| Value | Meaning |
| --- | --- |
| `"default"` | The CounterStrikeExtended server and hosted games: the built-in choice of the feature, which is "allow" unless the file says otherwise. The module: off. |
| `"off"` | Nobody uses the feature. |
| `"allow"` | Each player decides. |
| `"require"` | Every player uses it, whatever their own setting is. |

**While anything is required, only players with CounterStrikeExtended can join.** Others are refused with a message that
says where to get it. Players with a version that is too old are asked to update. Bots, HLTV and the host of a hosted
game are never refused.

If only some maps require a feature, stock players can join on the other maps. They are removed when a map that requires
it starts.

### Fog

| `show` | Meaning |
| --- | --- |
| `"map"` | The map's own fog, if it has any. No stock map does. This is the default. |
| `"on"` | The fog from this file, for everybody. |
| `"off"` | No fog, not even the map's own. |

CounterStrikeExtended players cannot turn off fog from `"show": "on"`. Stock players can, with `gl_fog 0`, and then see
farther. Only a required feature keeps them out.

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
| `sun_angle` | both | `[yaw, pitch]`, whole degrees | from the map |

For now both kinds look like flat fog. Free fog is then drawn denser and darker than the numbers say.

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

Soft smoke is always grey. If the game folder has its own `sprites/gas_puff_01.spr` with other colors, the player sees
the usual smoke with those pictures, even if the server requires soft smoke.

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
such as fences. A change applies at once. The option is hidden if the renderer cannot draw soft smoke.

## For plugin authors

| Native | What it does |
| --- | --- |
| `cse_set_feature` | Chooses one feature for this map. |
| `cse_set_fog` | Chooses the fog of this map. |
| `cse_feature_allowed` | Tells whether this map allows a feature, whoever decided it. |
| `cse_feature_required` | Tells whether this map requires a feature. |
| `cse_client_level` | Returns the extension level of a player's client, or 0 for other clients, bots and HLTV. |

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
itself. Plugins that look for that entity find none.

The client reports its level itself, so do not use `cse_client_level` as a security check. `csextended.inc` documents
the natives in full.

## For players

Options > Video lists these features under **Depends on the server**. Each is **Off** or **If server allows**, which is
the default. During a game the line below shows what the current server does with it. The console names are
`cl_cse_<name>`, such as `cl_cse_soft_smoke`. A change applies from the next map or connection.

`cse_status` in the console shows every feature of this client, the version in use or the reason why it is off, and the
server's fog.

If a server requires something your client cannot do, the client leaves before the map loads and tells you why.

In single-player every feature follows your own setting, and maps keep their own flat fog.

Your client tells every server that it is CounterStrikeExtended. If your own `setinfo` values leave no room for that,
the largest are left out for this connection, and the console names them.