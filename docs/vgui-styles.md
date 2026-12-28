# VGUI styles: Original and Smoked Tactical Glass

The game menus, Options, the server browser, the console and the Counter-Strike team, class, buy, scoreboard
and spectator menus support two styles. Pick one under Options → Interface → Interface style, or set
`vgui_style`:

| Style | `vgui_style` | Intent |
| --- | --- | --- |
| Original | `0` | The stock Counter-Strike 1.6 look. It gets bug fixes only, so every screen keeps its stock look. |
| Smoked Tactical Glass | `1` | A modern take on the same layouts: dark smoked glass, a warm amber accent, larger type and room around controls, in the spirit of current macOS. |

The style can be changed while menus are open. Both styles use the same resources and do not change network,
save, demo or exported-interface formats.

This page lists the changes made in the `feature/smoked-glass-refresh` branch, with before and after
screenshots taken at 1920×1080, and at 1024×768 where noted, against `origin/main`. Unless noted otherwise, all
screenshots are in Russian.

The GameUI dialogs are shared with Half-Life. In Half-Life, Original matches `origin/main` inside every window,
and Smoked restyles Options and Create Server the same way as in Counter-Strike.

## Original: bug fixes

The Original style keeps its stock look. These fixes make it behave as intended.

| Area | Before | After |
| --- | --- | --- |
| Parental lock dialog (Options → Content → Parental lock) | Opened as a 192×314 strip without OK and Cancel, because the Options window fitted its popup child to its own width. | Opens at its resource size, 492×375, with both buttons. A stray add-ons check box that the shipped resource lists is hidden. |
| Tooltips (for example the HUD radar settings) | The first tooltip of a session was sized for a zero-height font and dialogs opened later painted over it. Raising it crashed the client through a stale text line index. | The tooltip is sized with its font, shows above the dialog that owns it, takes no keyboard or mouse input, and the text line index is clamped. The Counter-Strike client's copy of the tooltip gets the same window fixes. |
| Cold start in Original | CS menus loaded their layouts before `config.cfg` set the style, so a start in Original kept Smoked-scaled geometry. | Menus replay their resource layout when the saved style differs from the one they loaded with. Button captions return to the stock inset instead of the narrower Smoked one. |
| Text drawn after a screen size query | A panel that asked for the screen size drew its text with the HUD message font. | The panel keeps its own font. |
| Slider thumbs | A resource `thumbwidth` was lost on scheme reload. | It survives in Original. |
| Combo lists after a live style switch | Lists opened in Smoked kept the Smoked font and row height in Original. | Lists return to the stock font and 33-pixel rows. |
| Dialogs after a live switch from Smoked | Tab rows and button caption insets kept the sizes of the style they were built in, so Options pages started 5 pixels higher and the window was 8 pixels narrower than after a cold start. Create Server kept its Smoked size, the server browser footer kept its Smoked button widths, and the add-server, password and browser settings dialogs kept their Smoked layout. | Tab rows and default caption insets follow the style, Create Server returns to its Original size, the server browser reloads its page, and the browser dialogs restore their resource layout and label alignment. After a round trip to Smoked and back, the Options window differs from a cold start by a single pixel. |
| Menu symbols on macOS | Menus, such as the server list's column menu and the Counter-Strike spectator menu, and the spectator bar drew their Marlett symbols as letters: `g` for check boxes, `4` for submenu arrows, and `3` and `4` for the previous and next player buttons. The bundled font was never registered for the game surface, and its Symbol-only character map was not used. | The symbols render as on Windows: solid check boxes in the menu colour and triangles for submenus and player buttons. |
| Team menu briefing after a live switch | The map briefing kept the colour of the style it was loaded in, white instead of the Original amber, and a scroll offset that hid its first lines. | The briefing is set again in the new style's colour and shown from the top. |
| Server browser filter summary | Ended in a stray `;` when no map filter was set, and showed a lone `;` before the game name was known. The game name was read with the buffer's byte size as its character limit. | Separators appear only between parts, and the game name is read with the buffer's character count. |
| Player list | Selecting a row that disappeared could read a null row. | The selection is checked first. |
| MOTD from a wide string | Wrote a fragment of the in-memory text and passed the wrong room for the local path. | Writes UTF-8 text and passes the remaining size. |
| Server text in CS handlers | An empty TeamNames message wrote before the name array. A 63-character map name overflowed the briefing path. Long location names lost their terminator. Tutor arguments were decoded byte by byte. | Counts and lengths are bounded, paths use `snprintf`, and tutor arguments decode as UTF-8. |
| Console and Create Server buffers | An empty console line indexed before the command buffer. `condump` dropped a character every 511 and cut non-ASCII text. Bot settings were formatted with `sprintf` into 128 bytes. | Buffers are bounded and quoted values are cleaned. |
| Russian and Polish scoreboard counts | Two to four players read "4 игроков" and "3 graczy". | The count reads as a label, "игроков: 4" and "graczy: 3", which is correct for every number. |
| HUD radar settings Apply button | Read "Примен.", the short GameUI token written for narrow stock buttons. | Reads "Применить", the dialog token. |
| Russian option labels | "Разрешить пользовательские дополнения" and the low-latency description were cut off. The low-latency description repeated its caption. | Shorter labels fit the stock widths, and the description is translated. |

## Smoked Tactical Glass: redesign

### Design direction

Smoked keeps the Original's layouts and resources, and redraws them as a modern macOS-like window:

- **Material:** blurred smoked glass panels with a 14-pixel corner radius. Content wells, fields and lists use
  a darker translucent fill, and edges are a quiet warm hairline instead of the Original's bevels.
- **Accent:** an amber accent, `#E4B137`, marks the default action, focus rings, selection, slider fills,
  checked boxes and progress. Text on the accent is near black.
- **Type:** titles are 24 pixels, form text 20, body text 16 and small text 14, scaled with the screen
  height. Text is warm white, and names and hints use a secondary grey.
- **Spacing:** a 16-pixel window inset, a 48-pixel header with a hairline rule, 32-pixel controls, and 8-pixel
  gaps between actions.
- **Controls:** tabs form a segmented control. Sliders have a thin accent track and a round knob, check boxes
  and radio buttons are drawn rather than bitmaps, scroll bars are a floating pill thumb, list headers are one
  flat row, and the dialog's default button is filled with the accent.

### Glass optics

The blurred backdrop behind Smoked panels is composited by a shader in both the SDL_GPU renderer (Metal,
Direct3D 12 or Vulkan) and the OpenGL renderer. `vgui_glass_optics` (archived, default `1`) picks its material:

| `vgui_glass_optics` | Material |
| --- | --- |
| `0` | Flat smoked glass: the blurred scene tinted and clamped to the Smoked contrast ceiling. |
| `1` | Liquid glass. Along a bevel inside the outline the backdrop is refracted towards the edge, with red, green and blue bent by slightly different amounts, and a rim light from the upper left traces the outline. The face is clearer than flat smoke: it darkens the scene less, saturates its colours, paints a thinner glaze and allows a slightly brighter ceiling, which the thinner glaze keeps within the same text contrast floors. Over bright scenes the face keeps the scene's contrast and hue and lowers its level instead of scaling it into the ceiling, so the backdrop stays recognisable, and the rim is stronger over dark scenes. |

In both materials the outline is a signed distance field, so the corners of the composite are anti-aliased
and follow the same circular arcs that VGUI paints the glaze and edge with. The bevel and rim widths scale
with the screen height, and stay inside the 16-pixel window inset, so window text sits on the even face.

The backdrop is the 3D scene. Without a map there is none, so the main menu and its loading screen capture their
background picture after painting it, and the glass blurs that instead.

Windows, menus and combo lists also blur the windows beneath them, so a covered window shows softly through
the one above it. A covered window is smoothed more than the scene, because text would leave blocky remains,
and has a wide bright edge and more contrast in the blur, so that it does not fade away. Windows and menus
cast a soft shadow on whatever is behind them and have a brighter edge. The scoreboard, chat, radar, spectator
bar and tutor messages belong to the HUD and cast none.

Menus and combo lists draw their selection plate and accent bar once per menu and glide them between rows
with a spring instead of jumping, at the same speed at any frame rate.

The shape, exposure, optics and spring math are adapted from
[rust-glass](https://github.com/MasterKPG/rust-glass) at `92ca11a5`, under the
[MIT License](../LICENSES/MIT.txt).

### Changes by area

| Area | Before | After |
| --- | --- | --- |
| Controls | Smoked reused Original bitmaps for check boxes and radio buttons, and drew raised list headers, scroll bars with arrow buttons and a track, and white progress blocks. | Every control is drawn in the Smoked material: anti-aliased rounded shapes, a segmented tab bar, accent sliders, capsule progress bars and pill scroll thumbs. |
| Buttons | Captions shrank to the resource width and stayed shrunk when the owner later widened the button. | Captions are fitted again on every layout. A dialog's declared default button keeps its accent while focus moves. |
| Lists | Rows sat tight against their text, and the whole table had a focus ring. | Rows have padding, list headers are one flat row with short separators, and the focus ring is gone. |
| Combo lists | Opened in large menu text with tall rows. | Open in the field's font in compact rows, with the item text over the field's text. |
| Alerts and query boxes | Showed a window menu icon and a left-aligned title, and their message touched the header. | The title is centred without a window menu, the message is centred under the header, and the actions form an equal-width row. |
| Tooltips | A translucent selection tint, with wrapped lines starting one space in. Single-line tooltips, such as server list column hints, were clipped. | An opaque rounded plate with body text and padding on every side. Wrapped lines start at their word, and single-line tooltips fit their text. |
| Options pages | Labels and controls followed the Original pixel grid, numeric fields showed `%f` zeros, and Sound kept the gap of the hidden HEV volume. | Body text throughout, trimmed numbers, the Sound gap closed with its labels on one edge, the key bindings list fills its page, the key-capture cell is a focused field, and the microphone test is a capsule meter. |
| Video, Audio, Voice and Mouse pages | Fixed resource layouts with unlabelled sliders, no device choices and a restart that came as a surprise. | Sectioned forms with labels in one column and controls in the next, percentages beside sliders, notes in the secondary colour under hairline section rules, and a scroll bar when a page is taller than the window. Original lays the same forms out with stock fonts and colours. |
| HUD radar settings | Value labels started against the larger Smoked slider knob. | Values end at the dialog edge. |
| HUD radar | A black backdrop, or with `hud_radar_bg 1` a separate, darker blur that did not match the panels. | The radar sits on the same glass as the other panels, in its own round or square shape, and fades with `hud_radar_opacity` and flashbangs. `hud_radar_bg` is gone. Original keeps the black backdrop. |
| Server browser | Footer actions clipped their captions, and the filter summary could overlap them. | Footer actions fit their captions, the summary takes the remaining space, and the window opens large enough for Smoked text. The right-click menu uses compact rows. |
| Add server dialog | The prompt sat on the header rule. The actions were a column of small-font buttons beside a larger Cancel, and the dialog opened off-centre. | A form: prompt and full-width address field under the header, examples in the secondary colour, and one row of actions with the primary action trailing. It opens centred on the browser and stays centred as test results expand it. |
| Server password dialog | The title was cut ("Сервер требует п..."), the server name overlapped the header rule, and the request was clipped. | The dialog widens for its text. Name and request sit under the header, the field sits beside its label, and Connect trails Cancel. |
| Server browser settings | The masterserver heading sat on the header rule. | The heading sits under the rule, labels are centred on their fields, and the format hint is secondary text. |
| Server details | The version rows did not follow the info grid. | They continue its label and value columns. |
| Console and Create Server | The console history and Submit did not fit the Smoked header and fonts, Create Server cut its bot weapon list, and its game options list stopped short of the page. | The console history fills the window above a fitted entry row. Create Server opens tall enough for its pages, and the game options list runs to the bottom of its page. |
| Connection dialog | The stock layout with a white block progress bar. | A status line over a progress row with Cancel, a file row for downloads, and a disconnect reason as a sized alert. |
| Player list | Two action rows. | The list fills the window, with the mute toggle at the leading edge and Close at the trailing edge of one row. |
| Team menu | Rows were centred buttons with a focus ring and the accent default fill. | Rows are taller, left-aligned form rows. Terrorist and Counter-Terrorist rows carry a dot in the match bar's team colours. |
| Class menu | The class name never appeared, because the stock resources load both labels under one field name. | The picture, the hovered class's name and the description are centred as one block. |
| Buy menu | Item facts were a run of text, and the category header repeated the title in the row font. | Facts form a two-column table that fits short screens. The category header is a small section header, and Auto-buy and Rebuy match the category width. |
| Scoreboard | Bright scheme dividers. | Hairline dividers in the header's edge colour. |
| Spectator bar | In free look, a blank health slot and a lone divider sat beside the player field. | The player field takes that space. |

## Screenshots

Each image shows `origin/main` on the left and the branch on the right. Apart from the in-game menus fixed by
the cold-start change and the screens below, every Original screen in the capture set matches `origin/main`
inside its window; only live content such as server rows and bot names differs.

### Smoked Tactical Glass

![Options → Interface](images/vgui-styles/smoked-opt3.jpg)

Options → Interface. Labels, check boxes and values share one body size, sliders are a thin accent track with a round knob, and OK carries the accent.

![Server browser](images/vgui-styles/smoked-d3-browser.jpg)

Server browser. Rows have more room, footer actions fit their captions, and the filter summary takes the space between them.

![Team menu](images/vgui-styles/smoked-02-team.jpg)

Team menu. Taller, left-aligned rows; the team rows carry a dot in the match bar's team colours.

![Class menu](images/vgui-styles/smoked-03-class.jpg)

Class menu. The hovered class's name appears, centred with the picture and description.

![Buy menu](images/vgui-styles/smoked-04b-buy-pistols.jpg)

Buy menu. Item facts form a two-column table.

![Server password](images/vgui-styles/smoked-pw.jpg)

Server password. The title and request fit, the field sits beside its label, and Connect trails Cancel.

![Add server](images/vgui-styles/smoked-addsrv.jpg)

Add server. A form under the header with one action row, centred on the browser.

![Create Server](images/vgui-styles/smoked-d2-create.jpg)

Create Server. Segmented tabs, an accent Start, and room for every page.

![HUD radar settings](images/vgui-styles/smoked-x2-radar-tooltip.jpg)

HUD radar settings. Values end at the dialog edge, Apply reads in full, and the tooltip is an opaque rounded plate.

### Original

![Team menu at 1024×768](images/vgui-styles/original-1024-02-team.jpg)

Team menu at 1024×768. A cold start in Original kept Smoked-scaled geometry, so the title sat outside a shrunken
window. The menu now opens in its stock layout. The MOTD, class and buy menus and the scoreboard had the same
fault, at 1280×720 and 1920×1080 as well.

![Scoreboard at 1024×768](images/vgui-styles/original-1024-05-scores.jpg)

Scoreboard at 1024×768. The same cold-start fault cut the scoreboard to its first column.

![Spectator bar and settings menu](images/vgui-styles/original-x5-spectator.jpg)

Spectator bar and settings menu on macOS. Marlett symbols drew as letters; they now render as on Windows.

![Server list column menu](images/vgui-styles/original-column-menu.jpg)

Server list column menu on macOS. The check box symbols printed as letters over the column names.

![Parental lock](images/vgui-styles/original-plock.jpg)

Parental lock. Opens at its resource size with OK and Cancel instead of a cut-off strip.

![HUD radar settings](images/vgui-styles/original-x2-radar-tooltip.jpg)

HUD radar settings. The tooltip shows above its dialog, and Apply reads "Применить".

![Scoreboard](images/vgui-styles/original-05-scores.jpg)

Scoreboard. Team counts read as a label, "игроков: 4", which is correct for every number.

