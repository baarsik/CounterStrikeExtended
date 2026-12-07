# Killfeed status icons

Original artwork for this project. The icons mark ReGameDLL kill rarity flags in
the Counter-Strike killfeed: killer blind, no-scope, wall penetration, through
smoke, flash assist, domination began, domination, revenge and in-air kills. The
headshot keeps its stock sprite.

Each icon is a lossless WebP that is white, with coverage stored in alpha. The
client draws it additively in the weapon sprite's tint, so it matches the stock
palette sprites. `cstrike/sprites/killfeed/` holds the 16-pixel-tall icons that
match the stock weapon sprites. `2x/` holds double-size variants, used when a
HUD replacement provides weapon sprites at least 32 pixels tall. Names follow
`kDeathRarityBadges` in `src/cstrike/cl_dll/death_message_extra.h`. A badge
whose icon is missing falls back to its bracketed text label. ReGameDLL marks a
domination's first kill with both domination flags; the killfeed then draws only
the domination-began icon.

The CS client target stages these files under `cstrike/sprites/killfeed/` on
every supported runtime platform and configuration.
