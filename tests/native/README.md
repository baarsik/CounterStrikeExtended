# Native component fixtures

`python3 tools/test.py` runs all of these fixtures with their inputs; see
[testing](../../docs/testing.md). The commands here run one of them by hand.

Subdirectories are independent CMake projects. Where present, their README
describes production bodies, controlled dependencies, covered inputs and
coverage limits. The options below cover the simpler projects that have no
README. These fixtures check individual components; full runtime builds are
described in the [build reference](../../docs/building.md).

The portable bundled-translation checks live in `tests/localization_resources`:

```sh
cmake -S tests/localization_resources -B build/localization-resources -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/localization-resources --parallel
ctest --test-dir build/localization-resources --output-on-failure
```

On macOS, configure with `-DCSE_LOCALIZATION_RUNTIME_ROOT=/absolute/runtime/root`
to also exercise the actual VGUI/filesystem loader for every supported language,
the Korean alias, stock catalogue families and English fallback. This uses the
existing runtime libraries with dummy SDL providers; it does not launch a game.
With a C++ compiler, `-DCSE_LOCALIZATION_NATIVE_TESTS=ON` also checks the portable
disk-text decoder (UTF-16 endian variants, surrogate pairs, BOMs and legacy bytes).
The real-loader option enables that decoder check automatically.

The [legacy text consumer fixtures](localization_text/README.md) run the actual
title-message initializer/parser against all bundled title files and the
[team-menu fixture](team_menu/README.md) checks every bundled map briefing.

Russian/Polish validation additionally covers [actual font/layout fit](../localization_resources/README.md),
[HL HUD Unicode](hl_message_utf8/README.md), [HL menu bounds and fit](hl_menu_localization/README.md), [VGUI1 text and bitmap fallback](vgui1_utf8/README.md),
and [shared startup language selection](interface_language/README.md).

The Interface language selector has [actual Options control checks](server_browser_ui/README.md#interface-options-page)
and [strict native preference reader checks](interface_preferences/README.md).

The match bar and server HUD have engine-free fixtures. `match_hud` checks when
the bar shows, how server overrides resolve each side, clock formatting and the
bomb clock's sources. `server_hud` checks the `CseHud` message encoding and the
AMXX module's per-player HUD state, batching and bomb handling.

`cse_feature_file` checks `cse_features.json`: reading it, every mistake with its place, and what a server decides for a
map, including the fog. `cse_features` checks the commands that carry the decision to players and to HLTV, the version
choice, the client marker and who is refused. Its case `client` also checks what the client reports to the server, and
which extension messages reach a feature. The suite runs the parts of the engine and of the AMXX module that send and
read it; `amxx/amxxmodule.h` stands in for the AMXX SDK and `module_stand_in.cpp` for the engine and ReHLDS. Its case
`module_messages` checks what the AMXX module sends to which player, when and how fast, and `joined` runs the module and
the production client against each other. Its cases `drawing`
(soft smoke, volumetric fog and ambient occlusion), `fog_feature` (volumetric fog) and `occlusion_feature` (ambient
occlusion) take the real features and let a stand-in for the renderer say what it can draw. `client_fog` runs the fog
code of the client library and the engine with and without a server's fog. `tests/fuzz/cse_feature_file` and
`tests/fuzz/cse_policy` search the parsers.

`cse_messages` checks the code that the server module and the client share for extension messages: the bytes of each
part, putting parts together and refusing damaged ones (`format`), the store of kept messages and its limits (`store`),
what one receiver gets when messages are replaced or removed while they wait or are half sent (`queue`), and how fast
(`pace`). `tests/fuzz/cse_messages` reads any bytes as received parts, and as the steps of a server whose player must
hold the same kept messages in the end.

`volumetric_fog` checks what volumetric fog reads from a map (the sun, and the grids of sun and sky) against plain
traces and values worked out by hand, how fast it stops, broken and costly map data, the limits of matched fog and
how much of a point is visible through fog. Its `fog_reference.*` holds the formulas in double precision for the tests
of the GPU: the steps that fill the view grid and how a reader finishes the fog in front of a surface.

`volumetric_fog_views` runs the engine's side of volumetric fog (`volumetric_fog.cpp` and the parts of the engine that
call it) with stand-ins for the renderer and for the work on a map's light: which fog every surface of a view gets, the
first view of a map, water, waiting, failures, and leaving a map or the game while the light is being worked out.

`smooth_light` compares the engine's gamma tables and light pages with values that were recorded before smooth light
existed, for five gamma settings, light styles, moving lights, the color filter and `gl_monolights`. It checks the
writer of the smooth light pages (`smooth_light_page.*`) against formulas in double precision, with even light, at the
edges of a surface, and with the light of the surfaces beside it known, known in part and unknown. The cases
`smooth-light-view-*` draw a small map with the engine's own functions and check which draws are marked for smooth
colors and what each wall's light is: with the setting off and on, after switching, a new gamma, a new map or a failure,
and with lights that move or flicker. They also check that each page is uploaded at most once for the world and once for
each brush model in a view, also when the light has changed while its walls were hidden, that views without new light do
not search the map for it, and that the shaders are created on the render thread together with the light of the map.

The cases `smooth-light-seam-*` light walls that are cut into pieces, as the map compiler cuts them. The two pieces must
have the same light on their shared edge beside a hard shadow, with mirrored and turned textures, with a piece between
them that is narrower than a luxel, under a moving light, and after a lamp that only one of them has is switched, also
while the wall is hidden. They check which surfaces a piece takes no light from, among them one whose light differs at the
edge by more than 24 of 255 steps, such as a lamp in a ceiling, that the light comes from the piece across the edge if
several have it, and that nothing is searched with the setting off.
Damaged maps with all surfaces at one place, in many models at once, with more than 65535 surfaces, with 32767 edges for
a surface or with a texture whose two axes are the same must stay within the limits of memory and time and read no light
outside a surface.

Two cases use the 25 stock maps, with the light that the engine's functions give them. They look for the maps in the
usual Steam folder, or in the folder that `CSE_LIGHT_MAPS` names, and are skipped without them. `smooth-light-maps`
measures how much brighter or darker the walls get, also behind a player, and compares that with fixed limits.
`smooth-light-map-seams` follows every edge that two surfaces share in one plane and compares the step of the light
across it with the setting off and on. No step may grow by more than 2 levels, except on the counted units of edge where
the light grids differ, where the map file holds two values for one place, or where a surface does not know the light
beyond its edge. It also limits the memory for finding the surfaces beside each other, and the time so generously that
only a far slower search fails on a busy computer.

The limit of 24 steps comes from these maps, at High. Without light from the next surface, a step grows by more than 2
levels on 159,327 units of edge. A new line stands on an edge that is smooth with the setting off, where the light from
the next surface makes the step larger than it is without that light.

| Largest difference | Units with a larger step | Units with a new line |
|---:|---:|---:|
| 16 | 76,059 | 1,805 |
| 20 | 72,660 | 1,899 |
| 24 | 70,727 | 1,993 |
| 28 | 69,447 | 2,153 |
| 32 | 68,670 | 2,277 |
| 48 | 67,904 | 2,537 |
| no limit | 68,014 | 2,902 |

A limit that shrinks where the light at the edge is dark gives more units with a larger step, also on dark walls.

`ambient_occlusion` holds the formulas of ambient occlusion in double precision (`occlusion_reference.*`) for the tests
of the GPU. It takes only the table of search directions from the shaders, and `directions` compares that with exact
cosines and sines. `steps` checks that no graphics card has to round a step close to half a texel where many texels
share the same step. The other cases `ambient-occlusion-*` check the formulas against values that follow from the shape
of a scene: a flat wall loses nothing at any angle and distance, the shade grows evenly toward the edge of two walls and
is deepest where three meet, and a railing leaves the wall far behind it alone. The shade of posts thinner than a texel
must not depend on the last bits of the depths beside them. The cases also check the sizes of the small pictures, the
darkest shade, the fade with the distance, the shade behind flat, matched and free fog (with the fog of
`../volumetric_fog/fog_reference.*`), and that the noise hides the steps of a dark wall under shade without making a
pixel brighter.

The cases `ambient-occlusion-fairness-*` draw a box figure at 400 places in 40 generated rooms with niches, crates and
stairs, with three wall and three figure brightnesses, at High and at Low, and compare how well it stands out with and
without the shade. The rooms are matched to the stock maps in how well figures stand out without the shade, how many are
hard to see, and how much darker a map's light is near corners. The limits come from the design: at most 0.5 percent of
the figures may go from clearly visible to weak along their outline, and 1 percent against the ring around them. When a
limit fails, lower the strength of the effect, not the limit: 0.4 is the highest in steps of 0.05 that keeps all of
them. These two limits count the figures that fall from 8 levels or more to below 7.2. `became weak` in the output is
the share of all that drop below 8. `mistakes` makes sure that the checks notice shade without its limits and shade that
is calculated after the players are drawn. `figure_test.h` holds the measurement for every effect that changes the
picture around players: the mean difference along the outline of a figure, and the difference between its outline and
the ring around it. `night-vision` measures how much darker whole views of the same rooms get. The styles of night
vision with phosphor amplify by a number divided by the mean brightness of the view, so they take a part of the shade
back. That brightness falls by 0.2 to 0.6 levels on average and by at most 1.8 levels, or 1 percent, in one view.
Figures of the real player models on stock maps were measured in the running game, outside these tests; the
[documentation of the effect](../../docs/client-features.md#ambient-occlusion) has both tables.

`ambient_occlusion_views` draws whole views of a small map with the engine's own functions, `ambient_occlusion.cpp` and
the real recorder of graphics calls, but without a graphics card. The cases check the order of drawing with and without
the shade for every mix of entities, the place and the strength of sprites, the color that water leaves for the view
under water, which views get shade, the fog that the shade has to know, the marks of volumetric fog and smooth colors on
every draw, that a failure turns the shade off until the next map with one line in the console, which renderers can draw
it, the quality, and that queued work keeps the values of its own view. `engine_view.*` is shared with `gpu_renderer`,
whose cases `occlusion-view-*` compare the pictures. `ambient_occlusion_views_tests print-calls` writes every graphics
call of a view without shade, to compare two versions of the engine by hand.

The cases `bloom-views-*` do the same for bloom over a map with a lamp on a wall, a lantern, a see-through lamp and a
sprite: without the feature, without lamps, with night vision and with a renderer that cannot draw it, every graphics
call is as before. They also check which lamps the renderer gets, with their places and colors, that a lamp that is
broken, dark or faded is not among them, which draws count as smoke before a lamp, that one that moves is in its new
place and one on a moving door where the engine draws the door, also while that starts from its place in the map, that
lamps go on from their light in the last picture only if the view shows the same as that, so not after a jump of the
eye, night vision, a time without a glow or a new map, but also with other views in the same frame, and that the glow
comes after the weapon and before night vision and the colors that lie over the whole view, such as those of a flash
bang.

`bloom` holds the formulas of bloom in double precision (`bloom_reference.*`) for the tests of the GPU. It gets the
lamps as the renderer does. The cases `bloom-*` check that nothing but lamps glows, that a lamp behind a wall or a
player does not, that every smaller picture holds the same light, how strong the glow is beside a lamp at 720 to 2160
rows, how much of it glass and fog leave, that smoke takes it long before the lamp is hidden, the sizes of the small
pictures, and that no pixel gets darker or takes more than the allowed share of the way to white. Deep inside a lamp the
glow looks at fewer depths: `bloom-large-lamps` compares it with one that looks at all, over striped lamps behind moving
bars, and allows 2.5 levels. Four other cases move something in small steps:

| Case | What must hold |
| --- | --- |
| `bloom-moving-lamps` | Small lamps at 48 places, at 720 to 2160 rows, among them 768, 900 and 960: the glow stays within 2.5 levels of its mean |
| `bloom-slow-views` | A view that turns, looks up and walks through a room with five lamps: 2.5 levels from the mean of 21 pictures, and as much for a single step |
| `bloom-picture-edge` | A lamp leaves the view: at most 6 levels for a quarter of a pixel, and the glow does not return |
| `bloom-half-covered` | A wall or a player covers a lamp: at most 24 levels for a quarter of a pixel, most of it at the last pixel, and the glow does not return |

The cases `bloom-fairness-*` draw box figures near lamps, dark figures before dark walls and figures before bright
doors, with two seeds and at 1080 and 1440 rows, and print how much easier or harder to see the glow makes them, for
both numbers of `../ambient_occlusion/figure_test.h`. The glow keeps no limits for that, which is why the module does
not allow it unless its owner does. The cases fail when the numbers get clearly worse than those that the glow was
chosen with: dark figures beside a lamp stand out from the ring around them up to 2.9 times and 11.3 levels more.
`bright-figures` makes sure that bright players away from lamps get no halo, and `hidden-figures` that a figure that
hardly differs from the lamp behind it stays hidden.

The cases `bloom-lamps-*` check how the client finds the lamps of a map: what a texture shows, how bright a surface is
lit, each rule and what must not count, the sun, the entities, and maps made to do harm. `bloom-lamps-stock-maps`
prints a table with the lamps of the installed stock maps and their textures, and fails if their number changes much,
if a wall that is known to look like a lamp becomes one, or if a lamp would shine into its wall. It looks for the maps
as `smooth_light` does and is skipped without them.

The cases `bloom-load-*` check the limit for what the lamps of a view cost, with the code of the renderer that cuts them
into triangles. Lamps behind each other stay within it, the nearest ones keep their light, also among many at the same
distance, and those of a usual view keep all of it. `bloom-load-entering` lets lamps come into a view all at once.
`bloom-load-moving` turns, zooms and walks through 144 maps of 12 kinds that are made to do harm, at random with fixed
seeds and with the limits that count when a map is loaded. From picture to picture, at a turn of 0.05 degrees and a walk
of 2.5 units, no lamp in sight may change its glow by more than 2.5 levels. Maps with other seeds exist on which a lamp
goes dark at once, because the limit of the work comes first: 8 of 15,000 ways. `bloom-load-parts` checks that the parts
of the scene that are prepared for smoke hold every pixel that is read for a lamp, also for one that fades and for one
as thin as a needle.
`bloom-views-stock-maps` prints a table with the most expensive of 1.4 million views of the installed stock maps, and
fails if one of them costs so much that a lamp would lose light.

`bot_settings` checks which bot type, number and level the New Game dialog shows,
what it saves and which settings Start sends, and in what order. `new_game` checks the
same through the actual dialog and its controls on macOS.

`options_video` checks the features on the Video page that depend on the server: their rows, the line for each status,
what Apply saves and that the texts fit in all ten languages. It uses the actual page and controls on macOS.

For a pure component, from the repository root:

```sh
cmake -S tests/native/numerics -B build/numerics-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/numerics-release --parallel
ctest --test-dir build/numerics-release --output-on-failure
```

Use a fresh Debug directory with `-DCMAKE_BUILD_TYPE=Debug`. On Windows initialize
the matching MSVC target and set `-DCSE_TARGET_ARCH=x86`, `x64` or `arm64` where the
fixture supports it. On Apple Silicon use `-DCMAKE_OSX_ARCHITECTURES=arm64` and
`-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0`. Sanitizer switches and required provider paths
are fixture-specific; read that fixture before execution. Real provider, device,
window and network probes are separate authorized actions, not implied by a build.

| Area | Starting points |
| --- | --- |
| CPU, counts and floating point | [CPU](cpu/), [numerics](numerics/), [A3D FP state](a3d_float_state/README.md) |
| ABI and module lifetime | [module loading](module_loading/), [game ABI](abi/), [launcher](launcher_bootstrap/README.md) |
| Save/demo/navigation/archive data | [save callbacks](callbacks/), [canonical archive](save_archive/), [demo](demo/), [navigation](navigation/), [HPAK](hpak_records/README.md) |
| HLTV decompression | [bzip2 selector rejection and round trips](hltv_bzip2/README.md) |
| Audio and voice | [sound](sound/), [WAV loading](wav_loading/README.md), [sound mixing](sound_mixing/README.md), [spoken sentences](spoken_sentences/README.md), [sequence files](sequence_parsing/README.md), [WAD loading](wad_loading/README.md), [A3D module/device ABI](a3d_module/README.md), [selected output/coexistence](a3d_live/README.md), [capture](voice_capture/README.md), [mixer](voice_mixer/README.md), [voice and the view entity](voice_view_entity/README.md), [caller wiring](voice_capture_wiring/README.md) |
| Steam and browser | [Steam](steam/), [service lifetime](steam_service/), [server](steam_server/README.md), [CEF](cef_host/README.md) |
| Bots | [bot brain interface and demo reading](botbrain/README.md), [New Game bot settings](bot_settings/), [New Game bot layout](zbot_layout/README.md), [New Game dialog](new_game/README.md) |
| Key bindings | [button commands of a binding](key_bindings/README.md) |
| Networked movement | [smoothed player interpolation](entity_interpolation/README.md), [client clock](client_clock/README.md) |
| Text and UI | [text encoding](text_encoding/README.md), [localized resources](localization_text/README.md), [UI lengths](ui_lengths/README.md), [death notices](death_notice/README.md), [Video options](options_video/README.md), [CS client messages](cs_client_messages/README.md), [VGUI1 Debug](vgui1_debug/README.md) |
| Built Apple Silicon client | [actual-library UI, font and module-load checks](mac_client/README.md) |
| Dedicated | [dedicated engine](dedicated_engine/README.md), [lifetime](software_lifetime/README.md), [dedicated host](dedicated_host/README.md), [admin](dedicated_admin/README.md), [standalone VGUI](vgui2_standalone/README.md) |
| Browser | [model/provider](server_browser/README.md), [actual VGUI/lifetime/original-view cases](server_browser_ui/README.md) |
| Input and bounded repairs | [gameplay shortcuts](gameplay_shortcuts/README.md), [system capture](system_capture/README.md), [timer](hud_timer/README.md), [notify](console_notify/README.md), [multisource](multisource/README.md), [network](network_platform/README.md), [fragment validation](netchan_fragments/README.md), [server queries](net_api_queries/README.md) |
| Native A3D contract | [buffers](a3d_buffers/README.md), [events/notifications](a3d_notifications/README.md), [resources](a3d_resources/README.md), [device](a3d_device/README.md), [spatial](a3d_spatial/README.md) |
| Renderer | [state/texture/ordered frames](render_state/README.md), [offline GPU shaders and adapters](render_gpu/README.md) |
| Studio models | [CS client renderer bounds](cs_studio_models/README.md) |
| Server input | [client messages, connections, rcon, names and limits](server_hardening/README.md) |
| Client input | [server messages, descriptions, resource lists and demos](client_messages/README.md) |
| Map surfaces and decals | [polygon, light, tracer and decal file limits](surface_limits/README.md) |
| Resource admission | [precache and decal index bounds](resource_precache/README.md) |
| KeyValues | [loaded values: duplicates, reloads, pool/heap values and parent values](keyvalues_values/README.md) |

To qualify a changed implementation, compare it with a pinned reference under
the same inputs and per-file policy. Preserve exact byte/count/state oracles and
failure cases; do not replace an expected result merely because native output
changed. Provider availability, component results, owning-file compilation and
full runtime acceptance are different evidence.

## Projects without a README

Use the common configure/build/CTest pattern above with the project directory.

| Project | Inputs and checks |
| --- | --- |
| `cpu` | Actual CPU discovery and fasttimer bodies; topology, counter units and conversion against an independent clock |
| `numerics` | `CSE_NUMERIC_SOURCE_DIR` selects current or pinned engine source; compares legacy conversion, angle bytes and cvar strings under their owning FP policies |
| `abi`, `callbacks` | ABI/table/callback and selected game-library fixtures; loading real game modules is separate from compile/layout checks |
| `entity_tools` | Engine-free [entity tools](../../docs/entity-tools.md) policy: selectors, patterns, class names, the `ent_fire` action table, value parsing, engine state rules, access, edict headroom and output budget; no running server |
| `hl_server_hardening`, `cs_server_hardening` | The complete Half-Life and Counter-Strike servers with a recording engine that enforces the real message limits: client commands, long texts, map, navigation, sentence, model and saved-game values; `CSE_ENABLE_SANITIZERS` adds ASan/UBSan. The CS project stages the ReGameDLL submodule with the production patch |
| `demo`, `navigation` | Explicit legacy records, bounds and round trips; no full game replay or navigation gameplay acceptance |
| `render_thread` | Actual render thread without SDL or a GPU: order, waits, the queue limit, failures, restarts, nested and inline work, object lifetime and, on Windows, window messages during waits; `CSE_RENDER_THREAD_SANITIZER=thread` adds TSan and `CSE_RENDER_THREAD_SOURCE` selects a changed copy |
| `module_loading` | `CSE_MODULE_SOURCE_ROOT` selects current/pinned SDK loader sources; actual owning/borrowed loads, factories and repeated leaf reloads |

For macOS ASan module-loading checks, set `CSE_MODULE_SANITIZE_LEAF=OFF` while
instrumenting the driver and production loaders. The external leaf alone remains
uninstrumented: a separate direct `dlopen` reproduction triggers Apple's ASan
ODR registration failure with an instrumented reloadable leaf. No global sanitizer
check is disabled. This is a fixture limit, not successful sanitizer leaf reload.

### Sound provider cases

Configure `tests/native/sound` with `CSE_SOUND_SDL_PROVIDER` set to the explicit
pinned architecture-matched SDL library. Windows also requires
`CSE_SOUND_SDL_IMPORT_ARCHIVE` for its matching import archive. Without a provider,
only transfer/ring cases build; the three provider cases are omitted.
Provider fixtures use SDL's dummy device and check format, PCM, ownership and
shutdown. They do not qualify physical effects output, rate conversion or voice.

### Steam provider and service cases

Ordinary CTest in `steam` / `steam_service` exercises incomplete-provider rejection;
it does not initialize a real SDK session. For explicit provider execution, verify
its artifact against [the lock](../../tools/qualification/fixtures/steam/lock.json)
and run `steam_provider_probe /absolute/provider --bind` for export binding, or
`steam_provider_probe /absolute/provider --client` for client initialization.
Set `SteamAppId=70` and `SteamGameId=70` in that process environment and use a
logged-in Steam client that owns Half-Life. These checks do not qualify server
authentication, encoded voice or complete gameplay.

For the real service fixtures, configure with
`CSE_STEAM_FIXTURE_PROVIDER=/absolute/pinned/provider`, then explicitly run
`steam_service_probe`. With AppID 10 (CS) or 70 (HL), invoke
`steam_service_module_probe` with absolute paths to its built owned module and
peer module to test repeated peer unload/reload and global cleanup.

`python3 tests/native/steam_service/check_staging.py --provider /absolute/provider
--target macos-arm64` checks restoration and hash-based staging rejection without
initializing Steam. Use `windows-x64` in the matching MSVC environment on Windows.

## Source provenance and binary inventories

Use the [qualification inventory/export commands](../../tools/qualification/README.md#source-and-binary-inventory)
to capture and verify a committed source reference, audit explicitly supplied
runtime architecture/imports, and compare native game exports against a retained
Win32 dump. Static inventories do not prove actual loading or gameplay. Preserve
exact upstream/reference/license text and pinned header baselines; approved
minimal active patches need their own hashes/provenance. The server-browser Valve
formatter patch preserves declarations, layout and output; its unmodified
upstream baseline remains separate. Build-policy checks use generated actual
owning commands, not replayed stale commands or fixture defaults.

Sound-provider, module-loading ASan, real Steam binding/service and inventory
commands above remain explicit boundaries. CTest dummy providers do not imply
physical output, live network/provider execution or full target acceptance.
