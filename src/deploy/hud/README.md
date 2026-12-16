# Match bar and server HUD icons

Original artwork for this project, drawn by `tools/generate_hud_icons.py` from
simple shapes. The match bar at the top of the Counter-Strike HUD and server HUD
elements use them: `ct` and `t` mark the team sides, `player` draws the alive
pips and the avatar stand-in for bots, `c4` and `defuse` mark the bomb and a
defuse in progress, and `clock`, `skull` and `star` are spare icons for
servers.

Each icon is a lossless WebP that is white, with coverage stored in alpha, so
the client can tint it. `cstrike/gfx/cse_hud/` holds 16-pixel icons and `2x/`
holds 32-pixel copies, which the client picks when an icon is drawn larger than
16 screen pixels. Servers name these icons `cse/<name>`, for example `cse/c4`.

To redraw them, run `python3 tools/generate_hud_icons.py` with `cwebp` on the
path; it writes both sizes here. The CS client target stages these files under
`cstrike/gfx/cse_hud/` on every supported runtime platform and configuration.
