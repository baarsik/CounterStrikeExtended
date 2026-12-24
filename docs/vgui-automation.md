# VGUI automation

Test scripts and coding agents can read and operate the game's VGUI2 menus with the `vgui_*` console commands. The commands list the visible controls with their roles, text, state and screen rectangles. They operate controls by injecting the same mouse and keyboard input that a player produces, so dialogs react exactly as they do to a person. Every command writes a result line, so a script never needs a screenshot or a human to know what happened.

The commands work only while `developer` is `1` or higher. Servers cannot run them: they are privileged commands, and servers cannot change `developer` either.

On macOS, [`tools/playtest.py`](playtest.md) starts a game without a visible window and runs these commands in it.

## Start the game for automation

Pass `-automation <dir>` and `+developer 1` on the command line:

```bash
./CSE.app/Contents/MacOS/CSEGameEntry -game cstrike -windowed -automation "$PWD/auto" +developer 1
```

While the game runs, it checks for `<dir>/commands.cfg` every 50 ms. It reads the file, deletes it and runs its lines as console commands. Every `[vgui]` result line goes to the console and is appended to `<dir>/results.log`. Write the inbox to a temporary name and rename it into place, so the game never reads a partial file. The game rejects an inbox larger than 8 KiB, or one with a command longer than 1023 bytes, which the console would cut short, without running any of it. The directory may be created after the game starts.

[`tools/vgui_automation.py`](../tools/vgui_automation.py) does this for you. It waits for the game to take any earlier batch, sends the commands between two `vgui_mark` commands, and prints the results between them, so late results of an earlier batch are not mixed in:

```bash
python3 tools/vgui_automation.py --dir auto "vgui_dump"
```

It exits with 0 when every command succeeded, 1 when any command failed, and 2 when the results did not arrive before `--timeout` (30 seconds by default). Pass each console command as one argument. Inside a command, put double quotes around a selector or text that contains spaces, or around an option value, as in `to="OptionsDialog >> OKButton"`. `vgui_type` and `vgui_settext` type the words without the quotes that group them.

The commands can also be typed in the console. The console is itself a VGUI dialog that holds keyboard focus while open, so close it before sending keys.

## Commands of the game itself

A game started with `-automation <dir>` also has these commands. They work while `developer` is `1`, wait in the same queue as the `vgui_*` commands, and print one `[auto]` line to the console and to `results.log`:

| Command | Effect | Result |
| --- | --- | --- |
| `auto_run <command>` | runs a console command and collects what it prints, up to 64 KiB | `[auto] ok run {"output":"...","truncated":false}` |
| `auto_screenshot <name>.webp` | saves the last complete frame in `<dir>`. A plain name, without quotes | `[auto] ok screenshot {"file":"...","width":...,"height":...}` |
| `auto_window show\|hide` | shows or hides the window of a `-headless` game | `[auto] ok window {"shown":true}` |
| `auto_ping` | answers when its turn comes | `[auto] ok ping {"pid":...,"headless":...}` |

A failure is `[auto] fail <verb>: <reason>`, and it skips the commands queued after it. `auto_run` refuses `vgui_*` and `auto_*` commands, whose results would come after its own. `tools/vgui_automation.py` ignores the `[auto]` lines, so an `auto_*` command that fails does not change its exit status: use [`tools/playtest.py`](playtest.md) for these commands.

Also with `-automation`:

- The game writes `<dir>/heartbeat` once a second. Its modification time shows that frames still run.
- `-automation-idle <seconds>` quits the game after that long with an empty queue and no new inbox file. `0`, the default, means never.

`-headless` runs the client without showing its window. It keeps real input and the Dock icon away, needs the Metal renderer and refuses to connect to a public server. It needs `-automation <dir>`: without it the game stops at start with `-headless needs -automation <dir>.`

## Start a game and join a team

This batch starts a listen server on de_dust2 with four bots and joins the Terrorists, using only the menus:

```bash
python3 tools/vgui_automation.py --dir auto --timeout 150 \
  "vgui_waitfor GameMenu timeout=60" \
  "vgui_click command=OpenCreateMultiplayerGameDialog" \
  "vgui_waitfor CreateMultiplayerGameDialog" \
  "vgui_click MapList" \
  "vgui_waitfor MapList/Menu" \
  "vgui_scroll MapList/Menu -10" \
  "vgui_click MapList/Menu/de_dust2" \
  "vgui_settext BotQuotaCombo 4" \
  "vgui_click SkillLevelNormal" \
  "vgui_click CreateMultiplayerGameDialog/OKButton" \
  "vgui_waitfor ClientMOTD timeout=60" \
  "vgui_click ClientMOTD/ok" \
  "vgui_waitfor TeamMenu*/terbutton" \
  "vgui_click \"command=jointeam 1\"" \
  "vgui_waitfor ClassMenu*/terror" \
  "vgui_click \"command=joinclass 1\"" \
  "vgui_waitfor ClassMenu* gone"
```

The map dropdown shows 12 of its 26 maps, so the script scrolls it before clicking de_dust2. Names and commands come from `vgui_dump` output, and they do not change with the game language.

## Read the screen

`vgui_dump` lists the visible controls that can be read or operated. Containers that only lay out other panels are left out, and each line is indented under its nearest listed ancestor:

```text
[vgui] begin dump screen=1280x1024 cursor=336,364 cursorvisible gameui=hidden focus=#4718664 hover=none modal=none windows=#1835036,#30540242
[vgui] #1835036 window path="StaticPanel/BaseClientPanel/TeamMenu[1]" class=CTeamMenu rect=204,288,872,448 popup
[vgui]   #4522053 button "1 ТЕРРОРИСТЫ" path="StaticPanel/BaseClientPanel/TeamMenu[1]/terbutton" class=Button rect=219,349,235,30 command="jointeam 1"
[vgui]   #4718664 button "5 АВТОВЫБОР" path="StaticPanel/BaseClientPanel/TeamMenu[1]/autobutton" class=Button rect=219,431,235,30 focus command="jointeam 5"
[vgui] end dump listed=11 panels=1216
```

The header gives the screen size, the cursor position, whether the cursor is shown, whether the game menu is shown, the elements with keyboard focus, under the mouse and holding a modal state, and the visible top-level windows from front to back.

Each element line has these parts:

- `#<id>`: a handle that stays valid while the panel exists. Use it to address the same element in later commands.
- The role and, when the control has text, the text as drawn. Labels hide hotkey markers, so `&1 ТЕРРОРИСТЫ` reads `1 ТЕРРОРИСТЫ`.
- `path`: the panel names from the root. Siblings that share a name get `[n]`, their order among those siblings.
- `class` and `rect=<x>,<y>,<width>,<height>` in screen pixels.
- Flags: `disabled`, `popup`, `focus`, `modal`, and `covered=#<id>` when another panel takes the mouse everywhere on the element.
- Fields the control reports, such as `checked=1`, `command="OK"` or `value=20 min=0 max=100`.

Lists and comboboxes add one `item` line per row. List rows that are on screen include their rectangle and `selected`.

| Role | Controls | Fields |
| --- | --- | --- |
| `window` | Frame and dialogs | text is the title |
| `button`, `toggle`, `checkbox`, `radio` | Buttons | `command`, `checked` |
| `menu`, `menuitem` | Menus and their items | `itemcount`, `checked`, `submenu` |
| `combobox` | ComboBox | `itemcount`, items with `selected` |
| `textentry` | TextEntry | `editable`, `multiline`, `masked` (passwords print as `*`) |
| `text` | RichText | the last 1023 characters |
| `label` | Label | |
| `list` | ListPanel | `itemcount`, visible rows with cells joined by ` \| ` |
| `listitem` | SectionedListPanel rows, such as key bindings | `selected` |
| `tab` | Property sheet tabs | `selected` |
| `scrollbar`, `slider`, `progress` | ScrollBar, Slider, ProgressBar | `value`, `min`, `max`, `window`, `vertical` |
| `panel` | Anything else | |

`vgui_dump all` also lists hidden and layout panels. `vgui_dump <selector>` limits the dump to the matching elements and everything inside them. `vgui_find <selector>` prints only the matches, and `vgui_find all <selector>` includes hidden ones, such as menu items scrolled out of view. `vgui_info <selector>` or `vgui_info @<x>,<y>` prints one element with its ancestors and the point where a click would land, or the panel that blocks it.

## Selectors

Commands find elements with selectors:

| Form | Matches |
| --- | --- |
| `#<id>` | the element with that handle, even when it is hidden |
| `@<x>,<y>` | the element that takes the mouse at that screen point |
| `<name>` | elements with that panel name, such as `OKButton` or `#GameUI_GameMenu_Options`. A panel without a name goes by its class name, as in its path |
| `<a>/<b>/<c>` | paths that end with these names. `**` matches any number of names, and a leading `/` anchors the path at the root |
| `name=`, `path=`, `role=`, `class=` | that property |
| `text=<text>`, `text~<part>` | the text, or part of it, ignoring surrounding spaces, `&`, and case in Latin, Greek and Cyrillic letters |
| `<field>=<value>` | a reported field, such as `checked=1`, `selected=1` or `command=OK` |

Names, paths, roles, classes and fields accept `*` and `?` wildcards and ignore case. Join conditions with `&`, as in `role=menuitem&text=de_dust2`. Use `<outer> >> <inner>` to match only inside an outer element, as in `"OptionsDialog >> role=tab"`. A backslash makes the next character literal, so a value can contain `&`, `>>` or `/`, as in `text=Q\&A`. A field value may also contain `/` without one, as in `command=engine exec maps/x.cfg`.

Selectors match visible elements only, except `#<id>`. A command that operates on one element fails when nothing matches or when several elements match, and its error lists up to eight candidates with their ids and paths.

Prefer names, paths and `command=` fields. Text depends on the game language and changes between translations.

## Operate controls

| Command | Effect |
| --- | --- |
| `vgui_click <target> [button=left\|right\|middle] [double] [item=<row>] [at=<x>,<y>]` | moves the cursor and clicks |
| `vgui_hover <target> [item=<row>] [at=<x>,<y>]` | moves the cursor |
| `vgui_scroll <target> <steps>` | turns the mouse wheel over the target, one notch a frame. Positive steps scroll up |
| `vgui_drag <target> by=<dx>,<dy>` or `to=<target>` | presses, moves over 8 frames and releases |
| `vgui_key <key>...` | presses keys or chords on the focused element, such as `enter`, `tab`, `down`, `ctrl+a` or `shift+end` |
| `vgui_type <text>` | types the text into the focused element |
| `vgui_settext <selector> <text>` | clicks the field, presses `ctrl+a` and types the text |
| `vgui_focus <selector>` | gives keyboard focus without clicking |
| `vgui_send <selector> <message> [key=value]...` | posts a VGUI message to the element, for controls that have no input path |

A target is a selector, and `item=<row>` aims at the middle of the part of a list row that the list shows, `at=<x>,<y>` at a point relative to the element's top-left corner. Without them, the click goes to the centre of the element's visible area, or to the first point of a 5×5 grid that reaches the element. If no point reaches it, the command fails and names the panel in the way.

Key names are the letters, digits, `f1`–`f12`, `enter`, `escape`, `tab`, `space`, `backspace`, `delete`, `insert`, `home`, `end`, `pageup`, `pagedown`, the arrows, punctuation names such as `comma` and `slash`, and the modifiers `shift`, `ctrl`, `alt` and `cmd`. Join a chord with `+`.

To set a slider, click at a point along its track: a click on the track moves the knob there, while a drag starts from wherever the press lands.

## Waits and order

Commands run in order, one input event per frame, so each click is handled before the next command starts. Reading commands run in the same frame as the command before them.

- `vgui_wait <seconds>` pauses the queue.
- `vgui_waitfor <selector> [timeout=<seconds>] [gone]` waits until a visible element matches, or with `gone` until none does. The timeout is 10 seconds by default.
- `vgui_then <command>` runs a console command when its turn comes, and the next step starts after it has run. It fails if the console command buffer is full.
- `vgui_gameui show|hide` opens or closes the game menu, which the engine toggles with Escape outside VGUI.
- `vgui_mark <token>` prints `mark <token>`, without `ok`, when its turn comes.
- `vgui_cancel` empties the queue and releases any mouse buttons and keys that automation holds. It acts as soon as it is read, so send it in a batch of its own.

When a command fails, the commands queued after it are skipped, because they were written expecting it to succeed. Marks still run, so a script that waits for its mark always gets an answer. Wait for the batch to finish before sending the next one, as the helper script does.

Every command except `vgui_mark` ends with one line that starts with `ok <verb>` or `fail <verb>: <reason>`, after any detail lines.

## Limits

- Moving the real mouse hands the cursor back to the player. The next automated action moves it again.
- The commands cover VGUI2: the game menu, its dialogs, and the Counter-Strike client's VGUI2 panels, such as the MOTD and the team and class menus. Half-Life's VGUI1 client menus and the HUD are not VGUI2 and do not appear.
- With the cursor hidden during play, no VGUI2 panel takes the mouse, so clicks fail. Open the game menu with `vgui_gameui show` first.
- Pages drawn by the embedded browser, such as an HTML MOTD, appear as one panel without their content.
