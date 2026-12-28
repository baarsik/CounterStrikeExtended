# Playtest tool

`tools/playtest.py` runs the game client without a visible window and drives it from the command line. It runs console and VGUI menu commands, saves screenshots and stops the game. A script or a coding agent can use it while you keep using the computer: there is no window or Dock icon, and real keyboard, mouse and gamepad input does not reach the game.

## Requirements

- macOS on Apple silicon. Other systems are not supported yet.
- A finished build. The tool runs the newest `build/runtime-macos-arm64-*` build; see [building.md](building.md).
- The game data: the `GameData` that the app imported from Steam, Steam's own `Half-Life` folder, or the folder that `CSE_GAME_DATA_DIR` names.
- A running Steam. While a session runs, Steam shows your account as playing Counter-Strike.
- Python 3.9 or newer. No packages are needed.

## Quick start

Run these from the repository root:

```bash
python3 tools/playtest.py start
python3 tools/playtest.py run version
python3 tools/playtest.py menu "vgui_click command=OpenOptionsDialog"
python3 tools/playtest.py menu "vgui_waitfor OptionsDialog"
python3 tools/playtest.py screenshot options.png
python3 tools/playtest.py stop
```

`start` returns when the main menu is drawn, which takes a few seconds.

## Commands

| Command | Effect |
| --- | --- |
| `start` | Starts a game and waits for its menu |
| `run <command>` | Runs a console command and prints what it printed |
| `menu <vgui_ command>` | Runs a `vgui_*` command and prints its result lines |
| `screenshot <file>` | Saves the image as `.webp` or `.png` and prints the path |
| `show`, `hide` | Shows the window, or hides it again |
| `batch <file>` | Runs commands from a file, or from standard input with `-` |
| `list` | Lists the sessions and forgets those whose game has ended |
| `stop` | Quits the game. `stop --all` quits every session |
| `clean` | Deletes the folders of sessions that are not running |

Every command takes `--session <name>` and `--json`. For `run` and `menu` they go before the command word, as in `playtest.py --session other run version`: everything after `run` or `menu` belongs to the console command, so `run version --session other` drives the `default` session. `start` also takes:

| Option | Effect |
| --- | --- |
| `--runtime <dir>` | Runs that build: the folder that holds `hl`, or a build folder |
| `--config <file>` | Runs this config at start |
| `--size <width>x<height>` | Image size, `1280x720` by default |
| `--record-audio <file>` | Writes the sound to the file. Without it there is no sound |
| `--idle-timeout <seconds>` | The game quits after this long with no command to run: 30 minutes by default, `0` for never |
| `--option=<argument>` | Also gives the game this command-line argument, such as `--option=-norenderthread`. Repeat it for more arguments or for a value: `--option=-port --option=27049`. The `=` is needed before a `-` |
| `--force` | Starts a session although four already run |

The `--config` file runs when the main menu appears, after the game's own `config.cfg`, so its settings take effect. `start` fails when the game cannot run it. It does not check the commands inside the file.

### run and menu

One argument is sent as the console command, unchanged. With several arguments, the tool quotes those that hold a space or `;`. A command cannot hold a line break or a `;` outside quotes: send one command at a time.

```bash
python3 tools/playtest.py run 'echo "a  b;c"'
```

The console does not say whether a command worked. An unknown plain console command therefore succeeds with empty output. A mistyped `vgui_` command fails:

```text
$ python3 tools/playtest.py menu vgui_clik
error: vgui_clik: the game gave no result; is the command name right?
```

`run` refuses `vgui_*` and `auto_*` commands, because it could not tell whether they worked: use `menu`, `screenshot`, `show` or `hide`. A config file cannot check them either, whether `--config` names it or `run` executes it with `exec`: it succeeds when such a command in it fails. An alias cannot be checked: `run` of an alias that holds such a command succeeds in the same way. `menu` likewise refuses `vgui_then` before a `vgui_*` or `auto_*` command: send that command itself.

A command that restarts the game, such as `_restart` or a video change that needs a restart, fails with `the game restarted and lost the command`. The session goes on. Wait until the menu is back, for example with `menu "vgui_waitfor GameMenu"`; a command sent while the game is still restarting can fail the same way.

The `vgui_*` commands and their selectors are described in [VGUI automation](vgui-automation.md).

### show and hide

`show` puts the window on its own desktop Space without taking focus. It is not visible over a full-screen app. Your input still does not reach the game.

### batch

A batch file holds one `run`, `menu`, `screenshot`, `show` or `hide` command on each line. Lines that start with `#` are comments. The text after `run` and `menu` goes to the game as written, without shell quoting. File names follow shell quoting. The batch stops at the first command that fails and names its line.

```text
# Open the options and look at them.
menu vgui_click command=OpenOptionsDialog
menu vgui_waitfor OptionsDialog
screenshot "options dialog.png"
run echo done
```

```bash
python3 tools/playtest.py batch options.batch
```

## Sessions

A session is one game with its own folder, `build/playtest/<name>/`. The name is `default` unless you give `--session`. At most four sessions run at once, unless you use `start --force`.

| Path in the session folder | Contents |
| --- | --- |
| `console.log` | What the game printed |
| `client/results.log` | The result lines of the commands |
| `user/` | The game's own player folder |
| `user/preferences/` | The game's own preferences |

A new start keeps the logs of the five earlier runs, as `console.1.log` to `console.5.log` and `client/results.1.log` to `client/results.5.log`, `.1` being the newest. `stop` keeps the folder; `clean` deletes it.

## Exit status and JSON

| Status | Meaning |
| --- | --- |
| 0 | Success |
| 1 | The command failed, or the tool was used wrongly |
| 2 | Timeout: the game did not finish in 120 seconds, or another playtest command held the session for too long (10 to 120 seconds, depending on the command) |
| 3 | The game is not running, or has not answered for 120 seconds and is left running |

With `--json` the tool prints one object. `ok` says whether the command succeeded; a failure adds `error` and `exit_status`.

```text
$ python3 tools/playtest.py --json run "echo hello"
{"ok": true, "session": "default", "output": "hello \n", "truncated": false}
$ python3 tools/playtest.py --json --session other run version
{"ok": false, "error": "session other is not running", "exit_status": 3}
```

## Isolation

Each session has its own player folder and its own preferences. Your own CounterStrikeExtended folder and preferences are neither read nor changed, so the menus come up in the default language.

Configs that the session's player folder does not have come from the game data folder. A new session therefore runs `cstrike/config.cfg` from there, and an `autoexec.cfg` or `userconfig.cfg` if the folder has one. When the game data is Steam's own `Half-Life` folder, these are the settings of the original game.

The tool does this with two variables, which you can also set for a game that you start yourself. Both take an absolute path.

- `CSE_USER_DATA_DIR` moves the player folder: configs, saves, downloads and `hl.conf`.
- `CSE_PREFERENCES_DIR` moves what the player folder does not hold: the embedded browser's profile, the server browser's settings, the server forms cache, and the settings that Windows keeps in the registry, such as the interface language.

One thing stays shared. An unsigned build keeps the embedded browser's encryption key in one Keychain item, which all runs of that build use.

## Limits

- A session is meant for local servers. With `-headless`, the game refuses to connect to a server outside loopback and private addresses. This does not cover the server browser's own queries, `rcon` or the `listen` command for multicast.
- `-headless` needs the Metal renderer. It refuses OpenGL (`-gl`).
- A session does not test the window itself: focus, full screen, display sync, real input or frame pacing.

## Self-test

After a change to the engine or to the tool, run:

```bash
python3 tools/playtest.py selftest
```

It takes about 15 seconds, uses sessions of its own, does not start when your own sessions leave no room for two more, and prints one line per check: `ok`, `fail` or `skip`, a name and what it measured. It exits with 0 when nothing failed. It checks the window, the frontmost app, the Dock, the screenshot, the menus, the frame rate, two sessions at once, the refusal of a public server, and that your own game folders and preferences did not change. For the refusal it tries to connect to `192.0.2.1`, an address reserved for documentation.

A check is skipped when it cannot say anything:

- The window check, unless a desktop was on every display for 80% of the time the game ran. A window of the game would not be on screen behind a full-screen app. A desktop is recognised by its menu bar, so a menu bar that hides itself also skips the check.
- The check of your folders, when they changed while another game was running. Other playtest sessions do not count.
- `stop-all`, when no game was started.
- The checks after a step that failed, which say `not run`.

The logs and images are kept when a check fails, or with `--keep`, and the tool prints where they are. `--runtime <dir>` checks another build.
