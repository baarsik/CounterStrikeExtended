# Match bar and server HUD elements

The Counter-Strike client draws a match bar at the top of the screen. It shows team scores, a pip for each
player alive, and the round time. When the bomb is planted, the center turns into a bomb timer. The bar needs
no server support, and it works on any server. On servers with only one team, such as kreedz or surf, the bar
stays hidden until both teams have players or a team scores. A server running the `csextended` AMXX module
can restyle the bar and add its own HUD elements: panels, text, images, bars, countdowns, Steam avatars and
team rosters. Both work with the Original and Smoked Tactical Glass UI styles.

> [!IMPORTANT]
> The `csextended` module requires ReHLDS. See [installing the module](extended-stats.md#requirements).

## For players

| Setting | Cvar | Default | What it does |
| --- | --- | --- | --- |
| Team score bar | `hud_scorebar` | `1` | The bar at the top. With `0`, the round timer stays at the bottom. |
| Bomb timer | `hud_c4timer` | `1` | Seconds to the explosion in the bar, or in a small box at the top when the bar is off. With `0`, a planted bomb shows only its icon. |
| Server HUD elements | `cl_cse_server_hud` | `1` | Accept elements and bar styling from servers. With `0`, the server's elements disappear at once and the bar goes back to its own look. |

All three are under Options → Interface.

The bomb timer uses the best source it has:

1. The exact explosion time from a server running the module with `cse_hud_bomb 1`.
2. A round time that the server sends with the plant, as ReGameDLL's `mp_show_bomb_timer` does. Other round
   times, such as the one a respawning player gets, carry the round's time and are ignored.
3. The server's `mp_c4timer`, read from its Steam rules when a round starts, counted from the plant. A player
   who joins while the bomb is planted does not know when it was planted, so this source is skipped until the
   next round.

When none of these is available, the bar shows only the bomb icon. A CT who starts defusing sees the defuse
progress as a second line under the fuse. With the module, other CTs and spectators see it too. A progress bar
counts as a defuse only when the game's "Defusing" notice arrives with it, so plugins' own bars are never shown
as one.

## For server operators

Install the `csextended` module as described in [server forms](server-forms.md#try-the-sample). The module
sends HUD messages only to clients that report `cl_cse_server_hud 1`, and only from the server frame, so
stock clients never see an unknown message. `addons/amxmodx/configs/csextended.cfg` sets `cse_hud_bomb 1`.
With it, capable clients get the planted bomb's exact explosion time, and CTs and spectators also see who is
defusing. Terrorists never get the defuser.

The module stages three example plugins under `addons/amxmodx/scripting/`:

| Plugin | Shows |
| --- | --- |
| `cse_hud_competitive.sma` | Five avatars for each team beside the bar, and HALF TIME or MATCH POINT in its center during the freeze time. |
| `cse_hud_zombie.sma` | The bar relabeled HUMANS and ZOMBIES, and each zombie's infection count. |
| `cse_hud_deathmatch.sma` | Each player's kill counter, a leaderboard of the three best players, and a draining respawn bar while dead. |

## For plugin authors

```pawn
#include <csextended>

public plugin_init() {
    // Both teams' avatars beside the bar, filled toward it.
    cse_hud_roster(0, 0, CseHudAnchor_Top, -230, 4, 32, 5, CseHudTeam_CounterTerrorist,
                   CSE_HUD_DIM_DEAD | CSE_HUD_REVERSE);
    cse_hud_roster(0, 1, CseHudAnchor_Top, 230, 4, 32, 5, CseHudTeam_Terrorist, CSE_HUD_DIM_DEAD);
}

public cse_hud_ready(player) {
    // The player's client now shows server HUD elements; set their own layer here.
    cse_hud_text(player, 0, CseHudAnchor_BottomLeft, 16, -120, "Welcome", {255, 255, 255, 255},
                 CSE_HUD_SHADOW);
}
```

Each player has two layers of 64 elements. Player 0 sets the broadcast layer, which every capable client
shows. A client index sets that player's own layer, which draws above the broadcast layer. Setting an element
with the same id replaces it. Setting identical content again sends nothing. Natives only update the module's
state, so plugins can call them from any callback, including while a game message is being written. The
module sends each player at most three messages every 20 milliseconds, so large changes spread over a few frames.

Positions are HUD units. `hud_scale` multiplies them, so elements keep their place and size on 1440p and 4K
screens. An element's `x` and `y` offset it from one of nine screen anchors. The element's matching corner,
edge midpoint or center sits on the anchor point, so `CseHudAnchor_BottomRight` with a negative `x` and `y`
keeps an element inside the bottom-right corner. While a player spectates or is dead, the top anchors move below
the spectator's top band, together with the score bar, and the bottom anchors move above its bottom band. The
radar covers the top-left corner, and unlike ordinary HUD messages, server elements are not moved out of its way,
so keep them clear of that corner.

| Native | Draws |
| --- | --- |
| `cse_hud_panel` | A filled rectangle, or Smoked Tactical Glass with `CSE_HUD_GLASS` when that style is active. |
| `cse_hud_text` | A line of UTF-8 text in the normal, small or large font, with optional shadow and alignment. |
| `cse_hud_image` | A tinted `.webp` or `.tga` image that the plugin precaches with `precache_generic`, or a built-in `cse/<name>` icon. |
| `cse_hud_bar` | A progress bar, horizontal or vertical. |
| `cse_hud_timer` | A countdown that the client runs on its own, as digits or a draining bar. |
| `cse_hud_avatar` | One player's Steam avatar. Bots and players without one get a player icon in their team's color. |
| `cse_hud_roster` | A row or column of avatars for a team or for chosen players, optionally with names and dimmed when dead. |
| `cse_hud_remove`, `cse_hud_clear` | Remove one element or a whole layer. |
| `cse_hud_scorebar` | Force the match bar on or off, or replace its center with a countdown or text. |
| `cse_hud_scorebar_side` | Override one side's team, label, color, score, alive and total counts, or icon. |
| `cse_hud_scorebar_reset` | Return the bar to the client's own values. |
| `cse_hud_supported` | Whether a player's client shows server HUD elements. |

The built-in icons are `cse/ct`, `cse/t`, `cse/c4`, `cse/defuse`, `cse/player`, `cse/skull`, `cse/clock` and
`cse/star`. They are white with coverage in alpha, so a color tints them.

`csextended.inc` documents every native, flag and limit. Text is cut to 127 bytes, labels to 31 and image paths
to 63. A message that fails validation is never sent.

For a player whose client lacks support, the natives still store the player's elements and return false. Use
that to fall back to `client_print` or HUD messages, as the examples do. If the player turns the elements on
later, the module sends what it stored.

## Protocol

`src/public/cse_server_hud.h` defines the `CseHud` user message that the module and the client share. Each
message is one operation: set an element, remove one, clear a layer, set the bar mode, set one side of the bar,
or set the bomb state. The client checks every field and drops a message that does not decode exactly.
`tests/native/server_hud` covers the encoding and the module's state. `tests/native/match_hud` covers the bar's
decisions and the bomb clock.
