# Extended health and armor

CSE supports signed 32-bit `HealthEx` and `BatteryEx` values and displays up to
99999 health and armor. The optional `csextended` AMXX module provides automatic
observation and explicit Pawn natives on **Win32 and Linux32** Counter-Strike and
Condition Zero servers. Half-Life is outside this extension's scope.

## Requirements

The `csextended` module runs only on a Counter-Strike or Condition Zero server with all of these:

| Component | Version |
| --- | --- |
| [ReHLDS](https://github.com/rehlds/ReHLDS), in place of Valve's HLDS engine | Add-on interface 3 (`REHLDS_API_VERSION_MAJOR`), as in all current 3.x releases |
| Metamod or [Metamod-r](https://github.com/rehlds/Metamod-R) | Any that runs AMX Mod X |
| AMX Mod X | 1.9.0 or later |

On a server without ReHLDS the module does not start. The server console and the AMXX log then say `csextended requires
ReHLDS and is not running`, `amxx modules` shows `newer` instead of `running`, and plugins that include `csextended` do
not load. The server itself runs on. The CounterStrikeExtended server is a 64-bit program and cannot load the module either.

## Build and install

Use CMake 3.27+, Ninja and an x86 MSVC environment on Windows:

```sh
cmake --preset amxx-win32-release
cmake --build --preset amxx-win32-release
```

On Linux, install a C++17 compiler and its 32-bit multilib development libraries:

```sh
cmake --preset amxx-linux32-release
cmake --build --preset amxx-linux32-release
```

Local builds report the version `devbuild`. Release builds come from the manual
**Build release** GitHub Actions workflow, which builds both platforms together with
the game and gives them the same version. Each archive includes the module, configuration,
Pawn includes and examples, documentation, and dependency notices. The source for each
release is in the
[CounterStrikeExtended repository](https://github.com/baarsik/CounterStrikeExtended)
under the tag named after its version, such as `202612.2`.

The configuration, Pawn API, and examples live in `src/amxx/csextended/deploy/`.
CMake stages them into the package's AMXX directories during the build.

The Linux workflow uses a pinned manylinux2014 i686 image with a glibc 2.17
baseline and links libstdc++/libgcc statically. Building locally on a newer Linux
distribution can raise the module's glibc requirement.

These presets build the module independently of the CSE runtime. A 64-bit module
is rejected. Each build writes `build/<preset>/package/`, containing the module,
config, Pawn include/example source and SDK license notices. Copy its
`addons/amxmodx/` tree into the server's game directory. Keep the accompanying
license notices with redistributed packages. The server must already meet the
[requirements](#requirements). The module uses the pinned AMXX **1.9.0.5303** SDK, the
standard engine interfaces and the ReHLDS add-on interface, without ReAPI or private
player offsets.

Add this line to `addons/amxmodx/configs/modules.ini`:

```text
csextended
```

When upgrading, replace both `cse_extstats` and `cse_forms` entries with the
single `csextended` entry and remove the old binaries from `modules/`. Move your
settings to `csextended.cfg` and recompile plugins with `#include <csextended>`.

Restart the server after installing or removing the module. Confirm `amxx modules`
lists `csextended` as running. Automatic mode needs no companion AMXX plugin. Compile
`scripting/example.sma` using the installed AMXX compiler to try `/cse_stats` in chat;
the example gives the caller 99999 health and armor. Use existing CStrike APIs to
grant kevlar/helmets; changing an amount preserves the current equipment type.

The module executes `addons/amxmodx/configs/csextended.cfg` (respecting
`amxx_configsdir`) at each map start before observation. Its default is:

```text
cse_extstats_auto 1
```

Changes take effect next frame. Setting 0 disables ordinary numeric observation;
plugins must synchronize damage/healing/armor changes themselves. Connection,
death/respawn, HUD resets and spectator-target changes still synchronize. Enabling
observation again forces current state. HLTV's periodic snapshots repeat published
cached values, so they do not secretly observe numeric changes in manual mode.

## Pawn API

```pawn
#include <csextended>

native cse_set_user_health(index, health);
native cse_set_user_armor(index, armor);
native cse_sync_user_stats(index);
native bool:cse_is_supported(index);
```

Setters and synchronization return 1 on success and raise native errors for invalid
or disconnected players. Bots can be stat subjects. Positive health does not respawn
dead players. Negative armor is an error. Synchronization republishes actual entity
fields after changes made through another API.

Nonpositive health kills a living player through the game DLL's client-kill path. The
module clears the player's one-second suicide cooldown (`CBasePlayer::m_fNextSuicideTime`
from AMXX's `common.games` gamedata) for this call and restores it afterwards, so the
kill is not ignored after a recent suicide and the player's own `kill` command keeps
its cooldown. If that gamedata entry is unavailable, the module logs this at load and
kills remain subject to the cooldown. A player who is not alive (`deadflag` other than
`DEAD_NO` or health at most 0), which includes observers and players who have not
joined a team, is not killed again; the call returns 1 without side effects. Otherwise
the setter returns 1 only if the player is dead afterwards and raises a native error
when the kill is refused, for example by a game DLL hook or by the cooldown when the
gamedata entry is unavailable.

Calls from message hooks queue setters and transmission until a safe server frame; this
also defers the kill path and its messages. A deferred call returns 1 when queued; the
already-dead guard applies when the queue runs, and a refused deferred kill is not
reported.

`cse_is_supported(index)` reports recognized **CSE identity**, independently of Ex
protocol support. Invalid/disconnected clients, bots, HLTV proxies, unanswered or
failed detection return false. Detection queries `cse_client=1` and separately
`cse_extstats_protocol=1`, expires after two seconds, and rejects stale connection
responses. CSE builds predating these markers cannot be reliably identified. These
markers express client capability; they are not authentication or an anti-cheat check.

## Values and compatibility

Entity health/armor remain game-owned **floats**, with the existing damage and
equipment behavior. Every integer through 99999 is exactly representable. Above
16777216, adjacent integers are not all representable: setters publish their actual
float readback rather than an independent integer shadow. Conversion truncates
positive fractions, keeps living fractional health at least 1, maps NaN/nonpositive
values to 0, and saturates infinity/large values before conversion to `INT32_MAX`.
Dead players publish health 0. Client state retains received 32-bit amounts; only
rendering caps them to 99999.

The unchanged legacy messages accompany Ex updates: health is bounded to 255,
armor to 999, and packed HLTV health to 127 while retaining FOV/flag behavior.
Entity amounts are never capped for fallback transmission. Stock clients retain
these safe limited displays. Updated clients work on servers without the module
using their legacy messages. Accurate larger values require the server extension.
Existing AMXX message hooks remain in the publication path and can block/modify
messages; an original game message and the module's canonical fallback can both
invoke callbacks. Buffered corrections follow the completed original with its
destination preserved, including unreliable delivery; BLOCK_ONCE is retained.
Legacy-only correction queues also run in manual mode without
changing the published Ex cache. Plugins overriding these messages must preserve the Ex contract
or deliberately block it. Do not register the Ex names for another payload: an
existing incompatible registration disables module publication and logs the reason.

Both messages have exactly **5 bytes**: unsigned player index, then a signed
little-endian 32-bit amount (`WRITE_BYTE`, `WRITE_LONG`). Values 0..2147483647 are
valid; -1 invalidates that player's stat, other negatives are rejected. Registrations
are resolved by name. Legacy message formats, prediction deltas and shared viewport
interfaces are unchanged.

Direct Ex packets go only to negotiated clients for their own stats or their
server-selected spectator target. Active players receive no new opponent stats;
scoreboard visibility rules remain unchanged. Health and known armor appear in the
spectator label; unknown armor is omitted. The local sprite HUD keeps three-position
alignment through 999 and grows to five positions, moving armor right as needed.

The module also sends changes and full cached snapshots every second through
`MSG_SPEC`, including bots. Existing HLTV relays can carry the registered user
messages. Stable late joins wait for the next snapshot on the broadcast timeline,
plus the relay's configured delay and network time. There is no immediate relay
state injection.

Demo playback keeps client Ex state while the engine corrects its clock; starting
or restarting a demo clears it through `InitHUD`. When the HLTV demo viewer seeks
backwards, it first sends each player's newest `HealthEx` and `BatteryEx` value
recorded before the target frame, or the invalid amount when none was recorded,
so the client matches linear playback to that point.

## Verification

The standalone production-code fixtures cover conversion/wire boundaries, identity,
manual/automatic observation, lifecycle, routing, message registration and hooks,
legacy precedence, sprite digits/layout and localized spectator formatting:

```sh
cmake -S tests/native/extended_stats -B build/tests/extended-stats -G Ninja
cmake --build build/tests/extended-stats
ctest --test-dir build/tests/extended-stats --output-on-failure
```

`tools/qualification/extended_stats_probe.py` prepares a controlled test plugin and
analyzes its runtime log into JSON. Use `--help` for compiler, optional RCON/client/
relay orchestration and output paths. Run the probe on a test server: it creates a
bot and changes its health/armor through the boundary sequence. When changing
message handling, also check the HUD, stock clients, spectators, HLTV, and demos.
