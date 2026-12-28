# Extended features and server policy

Some features of the CounterStrikeExtended client can affect play or need data from the server. The server decides
which of them its players may use. Without that permission they stay off, so a server that knows nothing about them
plays as before.

No such feature exists yet. This document describes how servers, plugins and players will control them. The names
`example_fog` and `example_sky` are made up. A server may allow a name that no client knows, and clients ignore it.

## For server operators

### Who decides

There are two ways to run such a server:

| Server | What decides |
| --- | --- |
| [ReHLDS](https://github.com/rehlds/ReHLDS) with Metamod, AMX Mod X and the `csextended` module | A plugin that calls `cse_set_features`, or else the cvar `cse_features` |
| The CounterStrikeExtended server | The cvar `sv_cse_features` |

If nothing is set, nothing is allowed. The choice is for the whole map.

**The module requires ReHLDS.** It does not run on Valve's HLDS or on the CounterStrikeExtended server. See
[installing the module](extended-stats.md#requirements).

| Cvar | Default | Where to set it |
| --- | --- | --- |
| `cse_features` | `""` | `addons/amxmodx/configs/csextended.cfg`. The module runs this file at the start of every map, so a value set elsewhere is replaced. |
| `sv_cse_features` | `""` | `server.cfg`, or `listenserver.cfg` for a game you host from the client. |

### What to write

```
cse_features "example_fog:1,example_sky:2"
```

| Value | Meaning |
| --- | --- |
| `"example_fog:1,example_sky:2"` | Allow these features, each up to the version after the colon. |
| `"none"` | Allow nothing. |
| `""` | No choice, so nothing is allowed. In `cse_set_features`: take the plugin's list back, so that `cse_features` decides. |

Always write the quotes. Without them the console ends the value at the first colon or comma, so
`cse_features example_fog:1` stores only `example_fog`. Put the setting in a config file and not on the command
line, where the quotes can get lost.

Names use `a-z`, `0-9` and `_`, and have up to 15 characters. Versions are 1 to 255. Spaces around an entry are
fine. Each name may appear once.

A name may not contain a word that the client blocks in commands from a server. For example, `tickrate` contains
`rate`, and `exit_signs` contains `exit`. It also may not start with `cl_`, `gl_`, `hud_`, `m_` or `r_`. Players who
watch through HLTV would lose the whole list because of such a name, so the server treats it as a mistake.

A change applies from the next map. During a map the choice stays as it is, so all players get the same answer.

The CounterStrikeExtended server runs `server.cfg` only on its first map. After you change `sv_cse_features` in that
file, restart the server or also enter the new value in its console.

### What players receive

The server sends its choice to every CounterStrikeExtended client that joins, before the client loads the map. Other
clients are sent nothing, and `serverinfo` stays as it is.

Two kinds of players do not receive it, because their client cannot tell the server what it is: those in a game without
[server forms](server-forms.md), such as Half-Life, and those whose `setinfo` values leave no room.

To see the choice, join with CounterStrikeExtended and enter `cse_status` in the console.

### HLTV

An HLTV proxy gets the choice as an extra key, `cse`, in its own copy of `serverinfo`, and passes it on to its viewers.
The server's real `serverinfo` does not have that key. Do not set a `cse` key yourself: HLTV viewers could read it as the
server's choice.

This works with the usual proxies. The space is smaller, though: the list may have 124 characters, and
`serverinfo` with the list 215. When it does not fit, viewers get no extended features and a message says so once per
map. Players on the server are not affected.

### When something is wrong

A list with a mistake is never used in part. The map then allows nothing, and a message says why: in the AMXX log
for `cse_features`, in the server console for `sv_cse_features`. The same happens when the list has more than 478
characters.

A wrong list from a plugin does not turn everything off. It is refused at once, as described
[below](#for-plugin-authors).

`amxx modules` must show `csextended` as `running`. On a server without ReHLDS it shows `newer`, and the server console
and the AMXX log say `csextended requires ReHLDS and is not running`.

## For plugin authors

| Native | What it does |
| --- | --- |
| `cse_set_features` | Sets the list for this map. An empty string takes it back. |
| `cse_feature_allowed` | Tells whether this map allows a feature, whoever decided it. |
| `cse_client_level` | Returns the extension level of a player's client, or 0 for other clients, bots and HLTV. Also 0 in games without server forms. |

```pawn
#include <amxmodx>
#include <csextended>

public plugin_init() {
    register_plugin("CSE Features Example", "1.0.0", "CounterStrikeExtended");
    register_clcmd("say /fog", "ShowFog");

    new map[32];
    get_mapname(map, charsmax(map));
    if (equal(map, "de_", 3)) {
        cse_set_features("example_fog:1,example_sky:2");
    } else {
        cse_set_features("none");
    }
}

public ShowFog(id) {
    if (!cse_feature_allowed("example_fog")) {
        client_print(id, print_chat, "This map does not use fog.");
    } else if (cse_client_level(id) == 0) {
        client_print(id, print_chat, "Only CounterStrikeExtended can show the fog of this map.");
    } else {
        client_print(id, print_chat, "This map allows fog.");
    }
    return PLUGIN_HANDLED;
}
```

Call `cse_set_features` from `plugin_precache`, `plugin_init` or `plugin_cfg`. The module decides in the first
server frame of the map. After that the native returns false and changes nothing. The list is forgotten when the map
ends, so call the native on every map.

A list with a mistake raises a plugin error and stores nothing. So does a list with more than 478 characters. The
plugin's earlier list then decides, or `cse_features` if there is none.

`cse_feature_allowed` is still false before the first server frame of the map, such as in `plugin_init`. After that the
answer is final for the map, for example in `client_putinserver`. It is the server's choice only: the player may have
turned the feature off.

`cse_client_level` also works from `client_connect` on. Level 1 is the current client. The client reports the level
itself, so do not use it as a security check. The level includes [server forms](server-forms.md), so it is also 0 for
a CounterStrikeExtended client in a game without them, such as Half-Life.

`csextended.inc` documents the natives in full.

## For players

Each feature will have its own cvar, `cl_cse_<name>`, such as `cl_cse_example_fog`. It is `1` by default and is
saved. With `0` the feature stays off, even where the server allows it. A change applies from the next map or
connection.

`cse_status` in the console shows what the current server allows and which version of each feature is in use. For a
feature that is not in use it also shows why.

In single-player every feature is allowed. A demo uses the choice of the server it was recorded on. Only in a demo from
a server with one player slot is everything allowed, as in single-player. Through HLTV only features that support HLTV
are used.
