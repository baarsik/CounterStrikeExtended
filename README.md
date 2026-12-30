# CounterStrikeExtended

CounterStrikeExtended is a modernized, source-built GoldSrc runtime for
**Counter-Strike 1.6** and **Half-Life**. It covers the engine, game modules,
shared UI, dedicated servers and HLTV, and runs natively on 64-bit Windows and
Apple Silicon Macs.

The project began as a fork of
[reBlackShadow/GoldSrc-SDK](https://github.com/reBlackShadow/GoldSrc-SDK). It
adds client features, fixes long-standing engine bugs, and hardens the parsing
of maps, models, downloads and network data. It stays wire-compatible with stock
servers and clients.

- **Native 64-bit runtime** for Windows x64 and macOS ARM64, with SDL3 for
  platform services and a Metal, Direct3D 12 and Vulkan renderer, plus a Linux
  x86-64 dedicated server.
- **Modern client features**, including an advanced radar, a chat window with
  history, custom crosshairs, a reworked killfeed, a new UI style and live
  language switching in ten languages.
- **Consistent movement at any frame rate**, with fixed 100 Hz movement commands
  while rendering and mouse look keep running at the full frame rate.
- **ReGameDLL server** with ZBot built in and an optional learned bot brain
  trained on player demos.
- **Hardened input handling** for maps, models, sprites, textures, audio,
  downloads, demos and network messages.

## Contents

- [Platform support](#platform-support)
- [Feature matrix](#feature-matrix)
- [Bug fixes](#bug-fixes)
- [New console variables and commands](#new-console-variables-and-commands)
- [Building](#building)
- [AMX Mod X module](#amx-mod-x-module)
- [Documentation](#documentation)
- [Acknowledgements](#acknowledgements)
- [Licensing](#licensing)

## Platform support

| Component | Windows x64 | Windows x86 | macOS ARM64 | Linux x86-64 | Linux x86 |
| --- | :---: | :---: | :---: | :---: | :---: |
| Client, listen server, dedicated server and HLTV runtime | ✅ Default | — | ✅ macOS 14+ | Dedicated server only, glibc 2.38+ | — |
| `csextended` AMX Mod X module (requires ReHLDS) | — | ✅ | — | — | ✅ |

The Windows x86 runtime has been removed; 32-bit builds produce only the AMX Mod X
module. The software client renderer has been removed. `swds` is a dedicated-server
engine only.

**Game assets.** Maps, models and most other game assets are not included; Half-Life
and Counter-Strike content must come from a legitimate installation. The exceptions
are interface translations and the ZBot files: bot profiles, the chatter database and
487 radio recordings. Counter-Strike 1.6 does not ship with ZBot, so these files cannot
be imported from a player's copy and are bundled instead. They are existing game
resources that the MIT license does not cover. See their
[origin](src/deploy/zbot/README.md).

**Compatibility.** Network protocol, demo and save formats match stock GoldSrc.
Raised engine limits stay within what the protocol already carries, and 64-bit
builds encode network values the way 32-bit builds do. Stock servers and clients
interoperate with this runtime. See [engine limits](docs/engine-limits.md).

## Feature matrix

Defaults apply to a fresh configuration; existing archived values are kept.

### Gameplay and input

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| Fixed 100 Hz movement commands with uncapped rendering, so bunny hops and stamina behave the same at any FPS | Client | On | `fps_override`, `cl_movcmd_rate_fixed` |
| `wait` timed by movement commands, so `+jump; wait` binds work at high FPS | Client | On | Follows fixed-rate movement |
| ReGameDLL movement negotiation and prediction of server movement restrictions | Client | On | `cl_regamedll_pmove` |
| Frame limiter that sleeps instead of spinning a CPU core | Client | On | `fps_sleep` |
| Prediction history raised from 64 to 512 commands | Client | Always | — |
| `toggle`, `+toggle` and `bindlist` commands | Client | Available | Console |
| Stricter filter for server-stuffed commands (slowhacking) | Client | Level 1 | `cl_filterstuffcmd`, Options |

### HUD and interface

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| Advanced radar (NextClient port): generated or overview map layers, names, health, trails, full-map scoreboard view | CS client | On | Options → Interface, `hud_radar_*` |
| Crosshair shapes (Cross, T, Circle, Dot) and an extra-small size, with live preview | CS client | Cross | Options → Multiplayer, `cl_crosshair_type`, `cl_crosshair_size` |
| Chat window with 100-line colored history, copy and sent-line recall | CS client | On | Options → Interface, `hud_chat_window` |
| Killfeed with assists and kill-rarity icons (blind, no-scope, wallbang, smoke and more) | CS client | On with ReGameDLL servers | — |
| Match bar with team scores, players alive and the round time, and a bomb timer after the plant; hidden on single-team servers | CS client | On | Options → Interface, `hud_scorebar`, `hud_c4timer` |
| Server HUD elements: panels, text, images, bars, countdowns, Steam avatars and team rosters, and a restyled match bar | CS client | On | Options → Interface, `cl_cse_server_hud`; server support via [AMXX module](#amx-mod-x-module) |
| Adjustable killfeed rows and display time | CS client | 4 rows | Options → Interface, `hud_deathnotice_max`, `hud_deathnotice_time` |
| Green and white phosphor night vision styles | CS client | Classic | Options → Interface, `cl_nvgstyle` |
| Whole-number HUD scaling for 1440p and 4K: sprites and numbers grow 2× or 3× with nearest sampling, while HUD text keeps its size to match the chat window and menus; the crosshair, sniper scope and radar stay in screen pixels, and the killfeed sizes its icons to its text | CS client | Automatic | `hud_scale` |
| Smoked Tactical Glass UI style across VGUI windows, menus and the killfeed | All games | Smoked | Options → Interface, `vgui_style`, [VGUI styles](docs/vgui-styles.md) |
| Live language switching; ten bundled languages including Russian and Polish | All games | Steam language; the installer's language on Windows | Options → Interface |
| Five-digit health and armor (up to 99999) | CS client | Automatic | Server support via [AMXX module](#amx-mod-x-module) |
| Server-provided VGUI2 forms from XAML layouts | CS client | Automatic | Server support via [AMXX module](#amx-mod-x-module) |
| Scoreboard avatars for non-friends and detection of bots disguised as players | CS client | On | `cl_verifyplayers` |
| Larger main menu and higher-contrast UI text | All games | Always | — |

### Networking and server browser

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| Selectable master servers: Steam, Varq or custom lists | Server browser | Varq | Server browser settings |
| DNS SRV lookup (`_hlds._udp`) for `connect` and Add Server | Client | On | [Server addresses](docs/server-addresses.md) |
| Favorites stored by host name, following server IP changes | Server browser | On | — |
| Game Info with server rules and advertised ReHLDS/ReGameDLL versions | Server browser | On | — |
| HTTP downloads that resume after an interruption, with parallel requests, size checks, retries with backoff and progress, speed and ETA | Client | On | `http_max_active_requests`, `http_max_requests_retries` |
| Smoother movement of other players: curved paths between snapshots, coasting and blending through late or lost packets, with the same interpolation delay reported to lag compensation | Client | On | Options → Interface, `cl_smoothinterp` |
| Even client clock: other players, animations and effects no longer step with the arrival of each packet. Demos and single player keep their timing | Client | On | `cl_smoothclock` |
| Feature file: a server allows, requires or turns off extended features and sets fog, also for single maps | Client, server | Soft smoke, volumetric fog and ambient occlusion allowed, bloom off, no fog, nothing required. The module allows no feature until the owner chooses | `cse_features.json`, `cse_feature_list`, `cse_status` ([details](docs/client-features.md)) |
| Raised client limits for temporary entities, beams, visible entities, models, BSP leaves and studio model vertices | Client | Always | [Engine limits](docs/engine-limits.md) |

### Rendering and media

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| Native renderer through SDL_GPU with 4× MSAA: Metal on macOS, Direct3D 12 or Vulkan on Windows. OpenGL stays available for compatibility | Client | Metal on macOS, Direct3D 12 on Windows | Options → Video → Renderer, `-metal`, `-d3d12`, `-vulkan`, `-gl`, `-nomsaa`, `-norenderthread` ([details](docs/building.md#graphics-renderers)) |
| Monitor choice for fullscreen and windowed play, remembered by the monitor's name; resolutions show their aspect ratio and the native size | Client | Primary monitor | Options → Video → Monitor |
| Keep the aspect ratio of a fullscreen resolution with black bars, or stretch it over the monitor; switches live | Client | Keep | Options → Video → Scaling, `vid_stretch_aspect`, `-stretchaspect` |
| Soft smoke: smoke grenades fade out at walls and floors instead of ending in a hard edge. Not with OpenGL; the server has to allow it | Client | On if the server allows it | Options → Video → Soft smoke and Effect quality, `cl_cse_soft_smoke`, `cl_effect_quality` ([details](docs/client-features.md#soft-smoke)) |
| Volumetric fog: a server's fog takes its light from the sun and sky of the map. Not with OpenGL; the server has to allow it and set fog, or the map has its own | Client | On if the server allows it | Options → Video → Volumetric fog and Effect quality, `cl_cse_volumetric_fog`, `cl_effect_quality` ([details](docs/client-features.md#volumetric-fog)) |
| Ambient occlusion: corners and the places where walls, floors and crates meet get a soft, subtle shade. It never changes players themselves, and what is behind them only a little. Not with OpenGL; the server has to allow it | Client | On if the server allows it | Options → Video → Ambient occlusion and Effect quality, `cl_cse_ambient_occlusion`, `cl_effect_quality` ([details](docs/client-features.md#ambient-occlusion)) |
| Bloom: lamps get a gentle glow. No server allows it unless its owner does, because it can show or hide players beside a lamp. Not with OpenGL or low effect quality | Client | On if the server allows it | Options → Video → Bloom, `cl_cse_bloom` ([details](docs/client-features.md#bloom)) |
| Smooth colors and light: the light of the map changes softly at lamps and shadow edges instead of in creases, and fine noise hides the steps between similar colors in dark walls and fog. The average brightness stays the same. Not with OpenGL | Client | On | Options → Video → Smooth colors and light, and Effect quality, `gl_smooth_light`, `cl_effect_quality` |
| Batched, indexed studio-model drawing | Client | On | `r_studio_batch` |
| WebP images for UI, fonts, logos and HLTV banners; lossless WebP screenshots | Client, HLTV | On | — |
| SDL3 windowing, input, audio and video playback | All | Always | — |
| MP3 music through libmpg123 in place of Miles | Client | Always | — |
| Output device and microphone choice; a chosen device that disconnects falls back to the system default and comes back when it reconnects | Client | System default | Options → Audio → Output device, Options → Voice → Microphone, `snd_device`, `voice_device` |
| High-quality mixer: filtered resampling of 8, 16 and 44.1 kHz sounds and a peak limiter instead of hard clipping, with the original timbre of 11 and 22 kHz sounds; switches live | Client | High | Options → Audio → Mixer quality, `snd_mixquality` |
| Player files kept in `~/Library/Application Support` or `%LOCALAPPDATA%` instead of the app | macOS app, Windows app | Always | — |

### Server and bots

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| ReGameDLL as the Counter-Strike game DLL | Server | Always | [Server backend](docs/building.md#counter-strike-server-backend) |
| Delta table with exact weapon attack timers, for fewer mispredicted shots | Server | Always | [Server backend](docs/building.md#counter-strike-server-backend) |
| ZBot with bot profiles, chatter and navigation, without Condition Zero content | Server | Built in | `bot_*`, create-server bot page |
| Learned bot, bbot, that moves, aims and fights like players while ZBot keeps game decisions, at four difficulties | Server | Off | "Bot type" in New Game, `bot_type bbot`, [Bot brain](docs/bot-brain.md#zbot-or-bbot) |

### Experimental

Experimental features are built by default. Configure with
`-DCSE_ENABLE_EXPERIMENTAL=OFF` to leave all of them out of the build.

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| Spectator cameras no longer draw a player's body around the camera: chase cameras pressed into a player by a wall behind them, and free look that starts at the watched player's position | CS client | On | `CSE_ENABLE_EXPERIMENTAL` |

### Developer tools

| Feature | Scope | Default | Configuration |
| --- | --- | --- | --- |
| VGUI automation: inspect and operate VGUI2 controls from the console | Client | `developer 1` | `vgui_*`, [VGUI automation](docs/vgui-automation.md) |
| Entity tools: list, inspect, change and create map entities on a running server | Server | Off | `sv_enttools_enable`, `ent_*`, [Entity tools](docs/entity-tools.md) |
| Component tests and runtime qualification tools | Build | — | [Tests](tests/native/README.md), [qualification](tools/qualification/README.md) |

## Bug fixes

These fixes apply to code inherited from
[reBlackShadow/GoldSrc-SDK](https://github.com/reBlackShadow/GoldSrc-SDK). The list
leaves out fixes to features added by this project and fixes ported back from
reBlackShadow's repository. Each entry links to the pull request with the full
description.

<details>
<summary><strong>Movement and gameplay</strong></summary>

- Bunny hops no longer stop on landing at high frame rates, because movement is
  sent as fixed 10 ms commands ([#76](https://github.com/baarsik/CounterStrikeExtended/pull/76),
  [#77](https://github.com/baarsik/CounterStrikeExtended/pull/77),
  [#82](https://github.com/baarsik/CounterStrikeExtended/pull/82)).
- `+jump; wait` scroll binds no longer merge into consecutive jump commands at
  high frame rates ([#82](https://github.com/baarsik/CounterStrikeExtended/pull/82)).
- Releasing a key bound to several button commands, such as `+jump;+duck`,
  releases all of them ([#148](https://github.com/baarsik/CounterStrikeExtended/pull/148)).
- Movement no longer freezes when high FPS and latency fill the prediction
  history. Landing slowdown, steep-ramp steps, crosshair recovery and scripted
  cameras no longer depend on frame rate ([#47](https://github.com/baarsik/CounterStrikeExtended/pull/47)).
- Movement commands no longer wait for the next packet at common frame rates
  ([#147](https://github.com/baarsik/CounterStrikeExtended/pull/147)).
- Slow mouse movement turns the view equally far to the left and to the right
  ([#147](https://github.com/baarsik/CounterStrikeExtended/pull/147)).
- The legs of a player who turns on the spot stop where the server poses them,
  at any frame rate ([#147](https://github.com/baarsik/CounterStrikeExtended/pull/147)).
- Faking packet loss no longer moves a player faster than normal on our server.
  Movement lost to real packet loss is still made up for
  ([#150](https://github.com/baarsik/CounterStrikeExtended/pull/150)).
- Players restricted by ReGameDLL plugins are no longer predicted into duck,
  jump or ladder movement and snapped back ([#63](https://github.com/baarsik/CounterStrikeExtended/pull/63)).
- Zero-duration screen fades hold at full alpha, and interpolation handles short
  pose history ([#38](https://github.com/baarsik/CounterStrikeExtended/pull/38)).
- The Counter-Strike scoreboard and spectator selection include the last player
  slot, and autobuy and rebuy files no longer leak their buffers
  ([#38](https://github.com/baarsik/CounterStrikeExtended/pull/38)).
- Saved games restore complete light style patterns
  ([#37](https://github.com/baarsik/CounterStrikeExtended/pull/37)).

</details>

<details>
<summary><strong>Rendering and audio</strong></summary>

- Luminance textures, mipmaps and narrow or odd-sized textures resample
  correctly ([#25](https://github.com/baarsik/CounterStrikeExtended/pull/25)).
- Missing sounds in custom weapon animations are no longer searched for on disk
  on every animation, which stalled frames
  ([#78](https://github.com/baarsik/CounterStrikeExtended/pull/78)).
- Streamed WAV caches survive eviction, failed sounds no longer stop the mixer,
  and empty VOX sentences are rejected
  ([#40](https://github.com/baarsik/CounterStrikeExtended/pull/40)).
- Models with masked textures, such as plants and trees, stay visible when a
  server fades them below half opacity ([#148](https://github.com/baarsik/CounterStrikeExtended/pull/148)).
- Voice chat keeps its volume and stops correctly when the server moves the view
  to another entity ([#148](https://github.com/baarsik/CounterStrikeExtended/pull/148)).
- Muting a player no longer mutes others who share the same local network
  address, on servers that send Steam IDs. Mutes saved for those players by older
  versions have to be set again. The server also tells these players apart for
  original clients ([#150](https://github.com/baarsik/CounterStrikeExtended/pull/150)).

</details>

<details>
<summary><strong>Networking and downloads</strong></summary>

- Split packets are reassembled in order, late fragments are kept, and
  decompression is bounded ([#59](https://github.com/baarsik/CounterStrikeExtended/pull/59)).
- Losing the network no longer closes the game with a fatal error. The client
  retries and times out as usual ([#148](https://github.com/baarsik/CounterStrikeExtended/pull/148)).
- The server sends updates at the `cl_updaterate` that a player asks for. The rate
  used to drop to little more than half, depending on the server's tick rate
  ([#150](https://github.com/baarsik/CounterStrikeExtended/pull/150)).
- A missing or damaged WAD file no longer closes the game. It returns to the menu
  and names the file, and a damaged download is removed so that connecting again
  downloads it. WAD files with several dots in their names load
  ([#150](https://github.com/baarsik/CounterStrikeExtended/pull/150)).
- A missing model that a server requires no longer crashes the client
  ([#150](https://github.com/baarsik/CounterStrikeExtended/pull/150)).
- Joining a server no longer waits forever when part of the server's data is lost.
  The client asks for it again, then reconnects, and gives up after about two minutes
  ([#162](https://github.com/baarsik/CounterStrikeExtended/pull/162)).
- Damaged HTTP downloads are no longer saved. A file whose size differs from the
  server's own is used only if the server does not send its copy
  ([#162](https://github.com/baarsik/CounterStrikeExtended/pull/162)).
- Network API callbacks can cancel and send requests without corrupting memory
  ([#162](https://github.com/baarsik/CounterStrikeExtended/pull/162)).
- HTTP downloads no longer leave the loading dialog stuck, leak failed requests,
  keep partial files or save HTML error pages as resources. Paths with spaces and
  paths longer than 128 bytes download correctly
  ([#67](https://github.com/baarsik/CounterStrikeExtended/pull/67)).
- Host names longer than 122 characters no longer lose port digits
  ([#69](https://github.com/baarsik/CounterStrikeExtended/pull/69)).
- Unreliable client events no longer inherit arguments or delays from earlier
  events in the same batch ([#53](https://github.com/baarsik/CounterStrikeExtended/pull/53)).
- `HPAK_RemoveLump` uses the caller's package and checks the MD5 before removing
  an entry ([#37](https://github.com/baarsik/CounterStrikeExtended/pull/37)).

</details>

<details>
<summary><strong>Interface</strong></summary>

- Scoreboard avatars load for players outside the friends list
  ([#60](https://github.com/baarsik/CounterStrikeExtended/pull/60)).
- Up and Right arrow navigation works across wrapped lines in text entries
  ([#20](https://github.com/baarsik/CounterStrikeExtended/pull/20)).
- Rich text rewraps when its scroll bar gets its final width
  ([#96](https://github.com/baarsik/CounterStrikeExtended/pull/96)).
- Localized strings stay within their buffers
  ([#5](https://github.com/baarsik/CounterStrikeExtended/pull/5)).
- Loading KeyValues no longer leaks an overwritten value
  ([#71](https://github.com/baarsik/CounterStrikeExtended/pull/71)).

</details>

<details>
<summary><strong>Security hardening</strong></summary>

Malformed or malicious servers, demos, maps and downloaded files can no longer
corrupt client, server or HLTV memory through these paths:

- Network fragments that overlap, end past the packet or arrive out of stream
  order, and oversized declared file-transfer sizes
  ([#59](https://github.com/baarsik/CounterStrikeExtended/pull/59),
  [#62](https://github.com/baarsik/CounterStrikeExtended/pull/62)).
- Engine and client messages, delta descriptions, HLTV delta and entity parsing,
  studio bounds, overview BMPs and WAD directories
  ([#99](https://github.com/baarsik/CounterStrikeExtended/pull/99)).
- BSP lumps, geometry references and visibility data
  ([#22](https://github.com/baarsik/CounterStrikeExtended/pull/22),
  [#24](https://github.com/baarsik/CounterStrikeExtended/pull/24)).
- TGA images, studio models and sprites ([#21](https://github.com/baarsik/CounterStrikeExtended/pull/21)).
- WAV metadata and resampling ([#15](https://github.com/baarsik/CounterStrikeExtended/pull/15)).
- Sound, model, event and decal precache indices
  ([#14](https://github.com/baarsik/CounterStrikeExtended/pull/14)).
- View entities, temporary effects, demo HUD commands and command boundaries in
  server-sent text, where `exit` is now privileged
  ([#53](https://github.com/baarsik/CounterStrikeExtended/pull/53)).
- Server movement lists, model indices and file consistency lookups
  ([#52](https://github.com/baarsik/CounterStrikeExtended/pull/52)).
- Formatted strings longer than the `CUtlBuffer` and debug-message buffers
  ([#79](https://github.com/baarsik/CounterStrikeExtended/pull/79)).
- CVE-2019-12900 in the bundled bzip2 decoder used by HLTV
  ([#26](https://github.com/baarsik/CounterStrikeExtended/pull/26)).

</details>

## New console variables and commands

All client cvars below are archived to `config.cfg`. Cvars marked
**privileged** cannot be changed by servers.

### Client and engine

| Cvar | Default | Description |
| --- | --- | --- |
| `cl_cse_ambient_occlusion` | `1` | Draw [ambient occlusion](docs/client-features.md#ambient-occlusion) where the server allows it; `0` leaves it out unless the server requires it. Applies from the next map or connection. Privileged. |
| `cl_cse_bloom` | `1` | Draw [bloom](docs/client-features.md#bloom) where the server allows it; `0` leaves it out unless the server requires it. Applies from the next map or connection. Privileged. |
| `cl_cse_soft_smoke` | `1` | Draw [soft smoke](docs/client-features.md#soft-smoke) where the server allows it; `0` keeps the usual smoke unless the server requires it. Applies from the next map or connection. Privileged. |
| `cl_cse_volumetric_fog` | `1` | Draw the server's fog as [volumetric fog](docs/client-features.md#volumetric-fog) where the server allows it; `0` keeps flat fog unless the server requires the feature. Applies from the next map or connection. Privileged. |
| `cl_effect_quality` | `1` | Quality of soft smoke, volumetric fog, ambient occlusion and smooth light: `1` High, `0` Low, which is cheaper for slow graphics cards. With Low the light of the map keeps its creases, and [bloom](docs/client-features.md#bloom) is left out unless the server requires it. Applies at once, except for the detail of the sunlight in free fog, which changes with the next map. Privileged. |
| `cl_movcmd_rate_fixed` | `1` | With `fps_override 1`, send movement at a fixed 100 Hz; `0` sends one command per frame. Privileged. |
| `cl_regamedll_pmove` | `1` | Negotiate ReGameDLL movement version 1.0 with servers that advertise it. Reconnect after changing. Privileged. |
| `cl_smoothclock` | `1` | Run the client clock evenly in multiplayer and correct it slowly from the recent packets; `0` follows each packet, as before. While on, `cl_fixtimerate` and `cl_clockreset` only affect demos. Cannot be set by servers. |
| `cl_smoothinterp` | `1` | Smooth other players between snapshots and through late or lost packets; `0` draws straight segments. Keeps the `ex_interp` delay that `lerp_msec` reports; between snapshots the drawn model can differ from the straight path lag compensation rewinds by a unit or two. Cannot be set by servers. |
| `cl_verifyplayers` | `1` | Query server status to find bots and SteamIDs hidden by faked player info. |
| `fps_sleep` | `1` | Sleep until the next capped frame instead of busy-waiting. Cannot be set by servers. |
| `gl_smooth_light` | `1` | Smooth colors and light: fine noise hides the steps between similar colors, and the light of the map is drawn without creases; `0` draws both as before. Not with OpenGL. Applies at once. Cannot be set by servers. |
| `http_max_active_requests` | `5` | Parallel HTTP resource downloads (1–30). |
| `http_max_requests_retries` | `3` | Retries for a failed HTTP download (0–10). |
| `r_studio_batch` | `1` | Draw studio-model meshes as batched, indexed draws. |
| `snd_device` | `""` | Sound output device by name; empty follows the system default. A device that is not connected plays through the default until it returns. Privileged. |
| `snd_mixquality` | `1` | Mixer: `1` High (filtered resampling of non-native rates, peak limiter), `0` Classic, the original mixer. Applies without a restart; a sound already playing switches when it next starts. Privileged. |
| `vgui_style` | `1` | UI style: `0` Original, `1` Smoked Tactical Glass. See [VGUI styles](docs/vgui-styles.md). |
| `vid_stretch_aspect` | `0` | Fullscreen resolution of another shape than the monitor: `0` keeps its aspect ratio with black bars, `1` stretches it. Applies at once. Privileged. |
| `voice_device` | `""` | Microphone by name; empty follows the system default. Ignored while Steam records the voice, which uses the microphone chosen in Steam. Privileged. |

### Counter-Strike HUD

| Cvar | Default | Description |
| --- | --- | --- |
| `cl_crosshair_type` | `0` | Crosshair shape: `0` Cross, `1` T, `2` Circle, `3` Dot. |
| `cl_nvgstyle` | `0` | Night vision: `0` Classic, `1` green phosphor, `2` white phosphor. |
| `hud_chat_window` | `1` | Open the chat window with history for `messagemode`; `0` uses the engine prompt. |
| `hud_deathnotice_max` | `4` | Killfeed rows (1–16). |
| `hud_scorebar` | `1` | Match bar at the top with scores, players alive and the round time. |
| `hud_c4timer` | `1` | Seconds to the explosion of a planted bomb, in the match bar or on its own. |
| `hud_scale` | `0` | Screen pixels per HUD pixel. `0` picks the largest whole number that keeps the HUD at least 720 pixels tall (2 at 1440p, 3 at 2160p); `1`–`8` choose one. Capped so the HUD stays at least 640×480. |
| `cl_cse_server_forms` | `1` | Show server-provided forms; `0` lets plugins fall back after reconnecting. Privileged. |
| `cl_cse_server_hud` | `1` | Show server HUD elements and match bar styling; `0` removes them at once. |

<details>
<summary><strong>Advanced radar (<code>hud_radar_*</code>)</strong></summary>

| Cvar | Default | Range | Description |
| --- | --- | --- | --- |
| `hud_radar_mode` | `1` | 0–1 | `0` classic radar, `1` advanced radar. |
| `hud_radar_map_mode` | `5` | 1–6 | Map layer: `1` overview, `5` generated textured, `6` generated flat. |
| `hud_radar_scale` | `1.15` | 0.5–3 | Radar size. |
| `hud_radar_map_scale` | `0.8` | 0.25–3 | Map zoom inside the radar. |
| `hud_radar_map_shift` | `0` | 0–1 | Move the map inward near its edges to reduce empty space. |
| `hud_radar_opacity` | `100` | 0–100 | Radar opacity, in percent. |
| `hud_radar_round` | `1` | 0–1 | Round radar shape. |
| `hud_radar_rotate` | `1` | 0–1 | Rotate the map with the view. |
| `hud_radar_fullmap` | `1` | 0–1 | Show the full map while the scoreboard (Tab) is open. |
| `hud_radar_shift_scoreboard` | `1` | 0–1 | Move the scoreboard aside for the full-map view. |
| `hud_radar_names` | `0` | 0–1 | Show player names. |
| `hud_radar_name_size` | `0.8` | 0.6–2 | Name text size. |
| `hud_radar_health` | `0` | 0–1 | Show player health bars. |
| `hud_radar_health_size` | `1.0` | 0.3–4 | Health bar size. |
| `hud_radar_tracks` | `0` | 0–1 | Show player movement tracks. |
| `hud_radar_map_mask` | `1` | 0–1 | Mask the map to the radar shape. |
| `hud_radar_map_smoothing` | `0` | 0–1 | Smooth the map texture. |
| `hud_radar_allies` | `1` | 0–1 | `1` show teammates the server reveals; `0` require line of sight. |

</details>

### Server

| Cvar | Default | Description |
| --- | --- | --- |
| `bot_type` | `zbot` | Which bot plays: `zbot` or `bbot`, the learned bot. It changes at the next round. See [ZBot or bbot](docs/bot-brain.md#zbot-or-bbot). |
| `bbot_skill_easy`, `bbot_skill_normal`, `bbot_skill_hard`, `bbot_skill_expert` | *(built in)* | How good bbots are at each `bot_difficulty`. See [Skill](docs/bot-brain.md#skill). |
| `bot_difficulty_t` | *(empty)* | Separate difficulty for terrorist bbots, for matches of two levels. |
| `bot_brain` | `0` | Who controls the bots of `bot_type zbot`: `0` ZBot only, `1` pass-through policy, `2` learned policy. |
| `bot_brain_model` | `botbrain/policy.bbmodel` | Policy model, relative to the game directory. |
| `bot_brain_model_t` | *(empty)* | Separate model for terrorist bots, for policy-versus-policy matches. |
| `bot_brain_team` | `1` | Let the team coordinator model lead learned bots; `0` leaves team play to ZBot. |
| `bot_brain_nav` | `1` | Route learned bots with the generated navigation. |
| `bot_brain_nav_break` | `1` | Learned bots break grates, windows and crates in their way where that is quicker. `0` leaves them the ways that others opened. |
| `bot_brain_nav_blocks` | `0` | With `1` learned bots tell each other which ways are blocked, and plan around them for a while. With `0` each frees itself. |
| `bot_brain_nav_ladders` | `1` | Learned bots take turns on ladders: they wait before one that their team uses, and make way on it. With `0` they climb into each other. |
| `bot_brain_nav_ride` | `0` | With `1` learned bots take lifts that a button beside them works, as on cs_siege. Off, as this has not been proven on a map as it is: in 47 rounds on cs_siege no bot had a use for the lift, and only on altered copies of it did bots ride (23 of 23 rides landed). With `0` they only keep from under lifts. |
| `bot_brain_nav_ways` | `1` | Learned bots take the jumps and drops that people were seen to make on the map (`maps/<map>.bbways`, shipped for de_dust2 and de_nuke) where that is quicker. `0` turns this off. See [Learned ways](docs/bot-brain.md#learned-ways). |
| `bot_brain_nav_log` | `0` | Print how learned bots fare on their routes: `1` failed moves, blocked and missing ways, stuck bots and why they stay, crushed ones and each round's counts, also of what smoke and flashes hid, `2` also every move that landed. See [Looking at it](docs/bot-brain.md#looking-at-it). |
| `bot_brain_lookout` | `0` | Have bots that have seen no enemy and look at a wall turn to likely threat positions; the turns make their view twitch. |
| `bot_brain_any_weapon` | `0` | Learned bots buy only the weapons the policy learned to fight with: AK-47, M4A1, AWP, Galil, FAMAS and the Desert Eagle. `1` lets them buy whatever ZBot does. See [Weapons](docs/bot-brain.md#weapons). |
| `bot_brain_senses` | `1` | Smoke and flashes hide enemies from learned bots, as from people and ZBot. With `0` they see through both. See [What a bot sees](docs/bot-brain.md#what-a-bot-sees). |
| `bot_brain_temperature` | `1` | Sampling temperature for view and movement decisions. |
| `bot_brain_onset` | `1` | Scales how often a still bot starts to turn or move when no enemy is visible. Policies from before the shipped one need `0.6`. |
| `bot_brain_odds_off` | `15` | Rules on learned bots' odds to leave out, as a sum. Policies from before the shipped one need `0`. See [what bbot is made of](docs/bot-brain.md#what-bbot-is-made-of). |
| `bot_brain_looks` | `2` | Held looks: with `2` a direction that a bot keeps for a while turns its view when no enemy is about, with `1` it only makes turns away from it rarer, with `0` the policy turns the view. See [Looks](docs/bot-brain.md#looks). |
| `bot_brain_looks_model` | `botbrain/looks.bbintent` | File of held looks, relative to the game directory. Without it bots play as with `bot_brain_looks 0`. |
| `bot_brain_looks_rein` | `0.3` | With `bot_brain_looks 1`, the factor on the odds of turns that leave the look. |
| `bot_brain_grenade_presence` | `1` | Learned bots throw ahead and smoke only where an enemy is likely at that time of the round (`maps/<map>.bbpresence`, shipped for de_dust2, de_inferno, de_nuke and de_train). `0` turns this off. |
| `bot_brain_grenade_lead` | `1` | Learned bots plan a throw from where they will be when they let go. `0` plans it from where they stand. |
| `bot_brain_grenade_places` | `0` | With `1` learned bots first try throws that people made from where they are (`maps/<map>.bbnadeplaces`, not shipped). |
| `bot_brain_grenade_log` | `0` | Print what learned bots plan, throw and give up. See [Grenade log](docs/bot-brain.md#grenade-log). |
| `bot_brain_hurry` | `0` | Run learned bots along their route in quiet parts of the map when their own keys do not. The rule takes and returns their keys so often that they seem to change their minds. |
| `bot_brain_pace` | `1` | How far ahead along ZBot's path a bot's goal leads it. |
| `bot_brain_rollout` | *(empty)* | Path prefix for recording learned-bot decisions for training. |
| `bot_brain_place_costs` | `0` | While `bot_brain_rollout` records, also charge learned bots for being in a teammate's way (`1`), for going back to where they just were (`2`) or for both (`3`). See [Learning from play](docs/bot-brain.md#learning-from-play). |
| `bot_brain_beside_cost` | `0.15` | What being in a teammate's way costs a second in a door or another narrow way, in kills; on open ground half. |
| `bot_brain_sidestep` | `0` | With `1` learned bots step around a teammate in their way by rule. `0` leaves that to the policy where it moves the bot, as the shipped one learned. |
| `bot_brain_play` | *(empty)* | Path prefix for recording what learned bots do as a spectator would see it, to compare them with people. |
| `sv_enttools_enable` | `0` | Enable the entity tools for the server console, rcon and the listen-server host. See [Entity tools](docs/entity-tools.md). |
| `sv_enttools_players` | `0` | Also let connected players run the entity tools. |
| `sv_enttools_maxfire` | `5` | Most entities one `ent_fire` acts on when it selects by name or class; `0` or less does nothing. |

| Command | Description |
| --- | --- |
| `ent_list [pattern]` | List entities, or those whose classname or targetname matches a `*`/`?` pattern. |
| `ent_info <entity>` | Print an entity's position, class, names, model, movement, render settings and flags. |
| `ent_getvars <entity>` | Store the entity in the `ent_last_*` cvars and run the `ent_getvars_cb` alias. |
| `ent_fire <entity> <action> [values]` | Change, move, touch, use or remove entities; `ent_fire 0 help` lists the actions. |
| `ent_create <classname> [key value ...] [\| key value ...]` | Create an entity in front of the player or at a given `origin`. |

### AMX Mod X module

| Cvar | Default | Description |
| --- | --- | --- |
| `cse_extstats_auto` | `1` | Synchronize extended health and armor automatically. |
| `cse_forms_require_client` | `0` | Reject connecting players whose client lacks server-forms support. This is a compatibility check, not authentication. |
| `cse_hud_bomb` | `1` | Send clients that show server HUD elements the planted bomb's exact explosion time, and CTs and spectators the defuser. |

### Changed defaults and values

| Cvar | Change |
| --- | --- |
| `fps_override` | Defaults to `1`: `fps_max` is honored and movement is sent at 100 Hz. `0` restores the stock 100 FPS cap. |
| `cl_filterstuffcmd` | Defaults to `1`. New level `2` applies a stricter filter to server-stuffed commands. |
| `cl_crosshair_size` | Accepts `extra_small` (or `4`). |
| `hud_deathnotice_time` | Now adjustable from Options → Interface. |

### Commands

| Command | Description |
| --- | --- |
| `toggle <cvar> [v1 v2 ...]` | Flip a cvar between `0` and `1`, or cycle it through the given values. Privileged. |
| `+toggle <cvar> [held released]` | Set one value while the key is held and another on release. Privileged. |
| `bindlist` | Print every key binding and the binding count. |
| `cl_clockstats` | Print how evenly the client clock has run since the last use, and how far it was ahead of the server's time. |
| `vgui_*` | Inspect and operate VGUI2 controls with `developer 1`. See [VGUI automation](docs/vgui-automation.md). |

## Building

Runtime builds require CMake 3.27+, Ninja, Python 3.9+ and a platform toolchain:

| Platform | Toolchain |
| --- | --- |
| Windows x64 | Visual Studio or Build Tools with the **Desktop development with C++** workload |
| macOS Apple Silicon | macOS 14+, Xcode with the Metal toolchain, and Half-Life installed through Steam |
| Linux x86-64 (dedicated server only) | Clang 18+ and glibc 2.38+ (Ubuntu 24.04 or later); on another host CPU, a toolchain file targeting `x86_64-linux-gnu` |

Build Release for the host from the repository root:

```sh
python3 tools/build.py
```

On Windows, run `py tools\build.py` from any terminal; the script enters the MSVC
environment itself. Use `--config Debug` or `--no-gpu-renderer` (OpenGL only),
and `--help` for the remaining options. The script
initializes the ReGameDLL submodule, installs Apple's Metal toolchain when it is
missing, and configures and builds the matching preset. On Linux, use the
`runtime-linux-x64-release` preset below; it builds the dedicated server only.

On macOS, `python3 tools/package_macos.py --output build/app` then creates
`Counter-Strike Extended.app`. On Windows, `py tools\package_windows.py --output build\app --installer`
creates the app and its installer. Apart from the [bundled exceptions](#platform-support), the apps
contain no Valve game files: on first launch they import them from your Steam copy of
Counter-Strike, on whichever drive it is installed. They need
Steam to be running with an account that owns the game ([macOS](docs/building.md#macos-app),
[Windows](docs/building.md#windows-app)).

### CMake presets

Each preset is also a workflow preset, so one command configures and builds it:

```sh
cmake --workflow --preset runtime-macos-arm64-release
```

On Windows, run CMake from the matching **Native Tools Command Prompt for VS**.

| Platform | Release preset | Debug preset | Release output |
| --- | --- | --- | --- |
| Windows x64 | `default` / `runtime-windows-x64-release` | `runtime-windows-x64-debug` | `build/runtime-windows-x64-release/runtime/Release/` |
| macOS Apple Silicon | `runtime-macos-arm64-release` | `runtime-macos-arm64-debug` | `build/runtime-macos-arm64-release/runtime/Release/` |
| Linux x86-64 | `runtime-linux-x64-release` | `runtime-linux-x64-debug` | `build/runtime-linux-x64-release/runtime/Release/` |

Debug builds use `build/<debug-preset>/runtime/Debug/`. Outputs keep the `cstrike/` and `valve/`
game layout and include interface translations and ZBot files; other game assets are supplied
separately. To pass configure options such as `-DCSE_ENABLE_GPU_RENDERER=OFF` or
`-DCSE_ENABLE_EXPERIMENTAL=OFF` ([experimental features](#experimental)), run
`cmake --preset <preset>` and `cmake --build --preset <preset>` separately.

### Dependencies

Pinned [native dependencies](cmake/dependencies/vcpkg/README.md) for Windows x64,
macOS and Linux x86-64 are bundled under `src/external/installed/`. On first configure, CMake
downloads and verifies the pinned [Steam API](tools/qualification/fixtures/steam/lock.json)
and [CEF](tools/qualification/fixtures/cef/lock.json) (over 300 MB)
into `build/providers/`. Set `CSE_PROVIDER_CACHE_DIR` to share that cache between
checkouts. On macOS the Steam API comes from the Half-Life installation when there is
one; Linux skips CEF. See
[building](docs/building.md#platforms-and-dependencies) to supply dependencies
yourself.

## AMX Mod X module

> [!IMPORTANT]
> The module requires a [ReHLDS](https://github.com/rehlds/ReHLDS) server with Metamod
> and AMX Mod X. It does not run on Valve's HLDS or on the CounterStrikeExtended server.

The optional `csextended` module for Windows x86 and Linux x86 Counter-Strike
servers exposes [extended health and armor](docs/extended-stats.md),
[server-provided VGUI2 forms and images](docs/server-forms.md) and
[server HUD elements](docs/server-hud.md) to Pawn plugins through
`#include <csextended>`. It also tells clients which
[extended features](docs/client-features.md) the server allows. Clients without CounterStrikeExtended keep the stock
messages.

![Server-provided VGUI2 forms](docs/images/server-forms-showcase.png)

## Documentation

| Topic | Document |
| --- | --- |
| Build options, dependencies and output layout | [docs/building.md](docs/building.md) |
| Running and adding tests | [docs/testing.md](docs/testing.md) |
| Runtime targets and source scope | [docs/project-scope.md](docs/project-scope.md) |
| Maintaining CMake targets and source inventories | [docs/build-system.md](docs/build-system.md) |
| Raised engine limits and compatibility | [docs/engine-limits.md](docs/engine-limits.md) |
| DNS SRV records and favorites by name | [docs/server-addresses.md](docs/server-addresses.md) |
| Learned bot brain and server integration | [docs/bot-brain.md](docs/bot-brain.md) |
| Extended health and armor | [docs/extended-stats.md](docs/extended-stats.md) |
| Server-provided VGUI2 forms | [docs/server-forms.md](docs/server-forms.md) |
| Match bar and server HUD elements | [docs/server-hud.md](docs/server-hud.md) |
| Extended features and the server's feature policy | [docs/client-features.md](docs/client-features.md) |
| VGUI automation for test scripts | [docs/vgui-automation.md](docs/vgui-automation.md) |
| Running the game without a window from scripts | [docs/playtest.md](docs/playtest.md) |
| Entity tools for server operators | [docs/entity-tools.md](docs/entity-tools.md) |
| Metal renderer benchmarks | [docs/metal-benchmark.md](docs/metal-benchmark.md) |
| Component tests and qualification tools | [tests/native](tests/native/README.md), [tools/qualification](tools/qualification/README.md) |

## Acknowledgements

- [ReGameDLL_CS](https://github.com/rehlds/ReGameDLL_CS) provides the Counter-Strike game DLL.
- [NextClient](https://github.com/CS-NextClient/NextClient) is the origin of the
  advanced radar, HTTP download manager, `toggle` commands and killfeed row limit.
- [Shadow's custom client](https://github.com/reBlackShadow/Shadows-CS1.6-CustomClient)
  by reBlackShadow is the origin of the chat window.
- [hzqst/GoldSrc-SDK](https://github.com/hzqst/GoldSrc-SDK) is the origin of
  several input-validation fixes.
- [SDL](https://www.libsdl.org/), [libmpg123](https://www.mpg123.de/) and the
  [Chromium Embedded Framework](https://bitbucket.org/chromiumembedded/cef) are
  used under their own licenses.

## Licensing

MIT covers authorized original contributions within the [root license scope](LICENSE).
Inherited Valve and id Software code and third-party components keep their own
terms. See [licensing](docs/licensing.md) for details.

Half-Life and Counter-Strike are trademarks of Valve Corporation. This project is
not affiliated with or endorsed by Valve.
