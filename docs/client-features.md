# Extended features and server policy

Some features of the CounterStrikeExtended client can affect play or need data from the server. The server decides
which of them its players may use. Without that permission they stay off, so a server that knows nothing about them
plays as before.

No such feature exists yet. This document describes how servers, plugins and players will control them. The names
`example_fog` and `example_sky` are made up. A server may allow a name that no client knows, and clients ignore it.

## For server operators

### Who decides

The first of these that has a value decides for the whole map:

1. A plugin that calls `cse_set_features`.
2. `cse_features`, a cvar of the `csextended` AMXX module.
3. `sv_cse_features`, a cvar of the CounterStrikeExtended server.

If none has a value, nothing is allowed. A server without the module skips the first two, and a stock server skips
the third.

| Cvar | Default | Where to set it |
| --- | --- | --- |
| `cse_features` | `""` | `addons/amxmodx/configs/csextended.cfg`. The module runs this file at the start of every map, so a value set elsewhere is replaced. |
| `sv_cse_features` | `""` | `server.cfg`, or `listenserver.cfg` for a game you host from the client. |

Install the module as described in [server forms](server-forms.md#try-the-sample).

### What to write

```
cse_features "example_fog:1,example_sky:2"
```

| Value | Meaning |
| --- | --- |
| `"example_fog:1,example_sky:2"` | Allow these features, each up to the version after the colon. |
| `"none"` | Allow nothing, and do not ask the next one in the order above. |
| `""` | No choice here. Ask the next one. |

Always write the quotes. Without them the console ends the value at the first colon or comma, so
`cse_features example_fog:1` stores only `example_fog`. Put the setting in a config file and not on the command
line, where the quotes can get lost.

Names use `a-z`, `0-9` and `_`, and have up to 15 characters. Versions are 1 to 255. Spaces around an entry are
fine. Each name may appear once.

A name may not contain a word that the client blocks in commands from a server. For example, `tickrate` contains
`rate`, and `exit_signs` contains `exit`. It also may not start with `cl_`, `gl_`, `hud_`, `m_` or `r_`. A client
can ignore all of `serverinfo` because of such a name, so the server treats it as a mistake.

A change applies from the next map. During a map the choice stays as it is, so all players get the same answer.

The CounterStrikeExtended server runs `server.cfg` only on its first map. After you change `sv_cse_features` in that
file, restart the server or also enter the new value in its console.

### When something is wrong

The server publishes its choice in the `serverinfo` key `cse`, for example `1,example_fog:1,example_sky:2`. The
first number is the extension level. `1` alone means that nothing is allowed.

A list with a mistake is never used in part. The map then allows nothing, and a message says why: in the AMXX log
for `cse_features`, in the server console for `sv_cse_features`. The same happens when the list is too long.

A wrong list from a plugin does not turn everything off. It is refused at once, as described
[below](#for-plugin-authors).

### How long a list may be

| Set with | Limit |
| --- | --- |
| `cse_features` or `cse_set_features` | All of `serverinfo` has at most 92 characters. |
| `sv_cse_features` | The `cse` key has at most 126 characters, and all of `serverinfo` at most 471. |

The module leaves room on purpose. A stock server stops when `serverinfo` is longer than 108 characters and then
changes, for example through a `serverinfo` line in `server.cfg`. The other 16 characters are for keys that you add
after the module has written its list. If you add more than that, the server can still stop.

On the first map the module decides before `server.cfg` runs. If that file adds `serverinfo` keys, a list that fits on
the first map may be too long from the next map on.

On a Counter-Strike server with no other keys, a list for the module may have about 65 characters. That is enough for
four names like `example_fog`. A server with many other `serverinfo` keys has less room. The `serverinfo` command
without arguments shows them all.

With more than 86 characters of other keys the module can write nothing at all, not even that nothing is allowed. On
the CounterStrikeExtended server `sv_cse_features` then decides.

Do not change the `cse` key with the `serverinfo` command. Such a value is not checked, and clients ignore all of
it if it has a mistake.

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

A list with a mistake raises a plugin error and stores nothing. So does a list that is
[too long](#how-long-a-list-may-be) even without other keys. The plugin's earlier list then decides, or the cvars if
there is none.

`cse_feature_allowed` can still be false before the first player connects, also while only bots play. From the
`client_connect` of the first player who is not a bot, the answer is final for the map. It is the server's choice
only: the player may have turned the feature off.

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
