#if defined _csextended_included
    #endinput
#endif
#define _csextended_included
#pragma reqlib csextended
#if !defined AMXMODX_NOAUTOLOAD
    #pragma loadlib csextended
#endif

// Extended health and armor.

/**
 * Sets a player's health and queues a HUD update from the actual entity value.
 *
 * @note Nonpositive health kills a living player through the game DLL's
 *       client-kill path, bypassing the one-second suicide cooldown without
 *       consuming it. An already dead player is not killed again. Positive
 *       health does not respawn a dead player.
 * @note The game stores health as a float. Integers above 16777216 may lose
 *       precision. The client retains the transmitted 32-bit amount, while
 *       the HUD displays at most 99999.
 * @note Calls from message hooks or publication callbacks can be deferred
 *       until the next safe server frame, including player death.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 *                  The player must be connected; bots are accepted.
 * @param health    New health as a signed 32-bit integer. Zero or negative
 *                  values kill the player; positive values set health.
 *
 * @return          1 if the request was applied or deferred. For a kill, 1
 *                  means the player is dead after the call.
 * @error           If index is out of range, disconnected, or an HLTV proxy,
 *                  or if the game refused an immediate kill.
 */
native cse_set_user_health(index, health);

/**
 * Sets a player's armor amount and queues a HUD update from the entity value.
 *
 * @note This changes the amount only. Use the CStrike equipment API to grant
 *       or change kevlar and helmets.
 * @note The game stores armor as a float. Integers above 16777216 may lose
 *       precision. The client retains the transmitted 32-bit amount, while
 *       the HUD displays at most 99999.
 * @note Calls from message hooks or publication callbacks can be deferred
 *       until the next safe server frame.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 *                  The player must be connected; bots are accepted.
 * @param armor     New armor as a signed 32-bit integer in the range
 *                  0 to 2147483647. Zero removes the remaining armor points.
 *
 * @return          1 if the request was accepted.
 * @error           If index is out of range, disconnected, or an HLTV proxy,
 *                  or if armor is negative.
 */
native cse_set_user_armor(index, armor);

/**
 * Queues a health and armor update using the player's current entity values.
 *
 * @note Use this after another API changes health or armor, including when
 *       automatic observation is disabled with cse_extstats_auto 0.
 *       Transmission waits until a safe server frame.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 *                  The player must be connected; bots are accepted.
 *
 * @return          1 if the synchronization request was accepted.
 * @error           If index is out of range, disconnected, or an HLTV proxy.
 */
native cse_sync_user_stats(index);

/**
 * Returns whether the client has been identified as CounterStrikeExtended.
 *
 * @note Detection is asynchronous. This returns false until the client has
 *       answered the CSE identity query successfully.
 * @note CSE identity and extended-stats protocol support are detected
 *       separately. A true result does not guarantee a protocol version.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 *
 * @return          Boolean true for an identified CSE client; false for
 *                  unknown or unsupported clients, invalid or disconnected
 *                  indices, bots, and HLTV proxies.
 */
native bool:cse_is_supported(index);

// Server forms and images.

/**
 * Registers a form from <amxx_datadir>/csextended/forms/<name>.xaml for this map.
 * Call from plugin_precache. Choose a lowercase asset name with letters,
 * digits, hyphens, or underscores.
 *
 * @param name       Bare form name, without the .xaml extension.
 * @return           True when the form is registered and valid.
 */
native bool:cse_forms_precache_form(const name[]);

/**
 * Registers an image from <amxx_datadir>/csextended/forms/ for this map.
 * Supply the bare asset name. The module tries .rgba, then .webp if .rgba is absent.
 * Call from plugin_precache. Persistent images can be reused from this
 * server's client cache on a later connection.
 *
 * @param name       Bare image name, without the .rgba or .webp extension.
 * @param persistent True allows reuse from this server's client cache across
 *                   connections. False keeps the image in the current session.
 * @return           True when the image is registered and valid.
 */
native bool:cse_forms_precache_image(const name[], bool:persistent = true);

enum CseFormMenu {
    CseFormMenu_Team = 1,
    CseFormMenu_TerroristClass,
    CseFormMenu_CounterTerroristClass,
    CseFormMenu_Buy,
    CseFormMenu_BuyEquipment
};

/**
 * Registers a map-wide replacement for a Counter-Strike stock menu in both
 * VGUI and old-style menu modes. Call from plugin_precache after registering
 * the form. The last successful registration for a menu takes precedence.
 * Clients use the stock menu until they can display the replacement.
 *
 * @param menu       Stock team, class, buy, or equipment menu to replace.
 * @param name       Bare name of an already precached form.
 * @return           True when registered for the current map.
 */
native bool:cse_forms_override_menu(CseFormMenu:menu, const name[]);

/**
 * Queues a precached form for a connected client once the layout and every
 * referenced image are ready to display. Replaces any existing form.
 *
 * @param player     Client index of the connected player receiving the form.
 * @param name       Bare name of a precached form.
 * @return           True when queued. Use an ordinary menu or retry when false.
 */
native bool:cse_forms_show(player, const name[]);

/**
 * Cancels a queued show or closes the player's current server form.
 *
 * @param player     Client index of the connected player whose form is dismissed.
 * @return           True when a form was queued or open.
 */
native bool:cse_forms_hide(player);

/**
 * Reports whether a client negotiated forms and finished synchronizing the
 * map's assets. Check cse_forms_show to verify availability of a specific form.
 *
 * @param player     Client index of the connected player to check.
 * @return           True when synchronization has finished for that player.
 */
native bool:cse_forms_ready(player);

/**
 * Receives an action from an interactive control on the player's current form.
 * Apply normal server-side authorization before changing game state.
 *
 * @param player     Client index of the player who submitted the action.
 * @param form       Bare name of the open form.
 * @param control    One-based index of a rendered control in declaration order.
 * @param value      Control value as a string. Buttons use an empty string,
 *                   checks and toggles use 0 or 1, radios use 1, sliders use decimal
 *                   integers, lists and dropdowns use zero-based indices, and
 *                   text fields use UTF-8.
 */
forward cse_forms_action(player, const form[], control, const value[]);

// Server HUD elements and the score bar.
//
// Clients that show server HUD elements set cl_cse_server_hud 1; stock clients
// never receive the CseHud message and see nothing. Each client has two layers
// of 64 elements: player 0 draws on the broadcast layer that everyone shares,
// and a player index draws on that player's own layer. Both layers use element
// ids 0 to 63 and are drawn together. Calls only update the server's state: the
// module sends changes from the next frames, at most three messages per player
// every 20 ms, and setting identical content again sends nothing. A player who
// enables the HUD later receives everything that is set for them.
//
// Coordinates are HUD units offset from the anchor, -4096 to 4096; sizes are 0
// to 4096. Colors are {red, green, blue, alpha}, 0 to 255. Text is plain UTF-8,
// cut to 127 bytes; control characters become spaces.
//
// Images name a relative path of lowercase letters, digits, '_', '-', '.' and
// '/', ending in .webp or .tga, at most 63 bytes. Precache plugin images with
// precache_generic in plugin_precache so clients download them. The client's
// built-in icons need no precache: cse/ct, cse/t, cse/c4, cse/defuse,
// cse/player, cse/skull, cse/clock and cse/star.
//
// Keep these values in sync with src/public/cse_server_hud.h.

enum CseHudAnchor {
    CseHudAnchor_TopLeft = 0,
    CseHudAnchor_Top,
    CseHudAnchor_TopRight,
    CseHudAnchor_Left,
    CseHudAnchor_Center,
    CseHudAnchor_Right,
    CseHudAnchor_BottomLeft,
    CseHudAnchor_Bottom,
    CseHudAnchor_BottomRight
};

// Text alignment within the element's width; the default follows the anchor.
#define CSE_HUD_ALIGN_AUTO      0x0000
#define CSE_HUD_ALIGN_LEFT      0x0001
#define CSE_HUD_ALIGN_CENTER    0x0002
#define CSE_HUD_ALIGN_RIGHT     0x0003
// Text and timer fonts. CSE_HUD_FONT_NUMBERS uses the HUD's digit sprites.
#define CSE_HUD_FONT_NORMAL     0x0000
#define CSE_HUD_FONT_SMALL      0x0004
#define CSE_HUD_FONT_LARGE      0x0008
#define CSE_HUD_FONT_NUMBERS    0x000c
// Panel: Smoked Tactical Glass when the client uses that UI style.
#define CSE_HUD_GLASS           0x0010
// Panel, avatar and roster: a one-unit outline. A visible outline color sets it.
#define CSE_HUD_OUTLINE         0x0020
// Image: additive blending, as HUD sprites draw.
#define CSE_HUD_ADDITIVE        0x0040
// Bar: fill from bottom to top. Roster: stack slots vertically.
#define CSE_HUD_VERTICAL        0x0080
// Bar: fill from the far end. Roster: fill slots from the far end.
#define CSE_HUD_REVERSE         0x0100
// Avatar and roster: dim dead players.
#define CSE_HUD_DIM_DEAD        0x0200
// Roster: each player's name under the avatar, in light gray.
#define CSE_HUD_NAMES           0x0400
// Hide the element while the viewing player is dead or observing.
#define CSE_HUD_HIDE_WHEN_DEAD  0x0800
// Text and timer: a dark drop shadow.
#define CSE_HUD_SHADOW          0x1000
// Timer: seconds and tenths instead of minutes and seconds.
#define CSE_HUD_TENTHS          0x2000
// Timer: a bar that drains over the timer's time instead of digits.
#define CSE_HUD_TIMER_BAR       0x4000

// Leaves a score bar side's number as the client shows it.
#define CSE_HUD_KEEP            -1

enum CseHudTeam {
    // Score bar sides: keep the side's team (CT left and T right by default).
    CseHudTeam_Auto = 0,
    CseHudTeam_Terrorist,
    CseHudTeam_CounterTerrorist,
    // Rosters only: show the players in the players bit mask.
    CseHudTeam_Players
};

enum CseHudSide {
    CseHudSide_Left = 0,
    CseHudSide_Right
};

enum CseHudBarMode {
    // Shown while both teams have players or a score is not zero.
    CseHudBar_Auto = 0,
    CseHudBar_Show,
    CseHudBar_Hide
};

enum CseHudTimerMode {
    // The round and bomb timers.
    CseHudTimer_Auto = 0,
    CseHudTimer_Hidden,
    // A countdown from the given seconds instead of the round timer.
    CseHudTimer_Countdown,
    // The given text, up to 15 bytes, instead of the round timer.
    CseHudTimer_Text
};

/**
 * Reports whether a player's client shows server HUD elements.
 *
 * @note Detection is asynchronous: this is false until the client answers the
 *       module's query. cse_hud_ready fires when it becomes true, including
 *       when the player turns the client option on later.
 *
 * @param player    Client index, 1 to MaxClients.
 * @return          True when the client accepts server HUD elements.
 * @error           If the index is out of range.
 */
native bool:cse_hud_supported(player);

/**
 * Draws a filled rectangle.
 *
 * @param player    0 for the broadcast layer, or a client index for that
 *                  player's own layer.
 * @param element   Element id, 0 to 63, in the chosen layer. Replaces the
 *                  layer's element with this id.
 * @param anchor    Screen point that x and y offset from; the panel's matching
 *                  corner, edge midpoint or center sits on it.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param width     Width in HUD units.
 * @param height    Height in HUD units.
 * @param color     Fill color.
 * @param flags     CSE_HUD_GLASS, CSE_HUD_OUTLINE, CSE_HUD_HIDE_WHEN_DEAD.
 * @param outline   Outline color; a nonzero alpha adds CSE_HUD_OUTLINE.
 *
 * @return          True when stored for the broadcast layer, or stored for a
 *                  player whose client shows server HUD elements. False for a
 *                  player who is not in game, a bot or an HLTV proxy.
 * @error           If the player index, element id, anchor, coordinates,
 *                  sizes or flags are out of range.
 */
native bool:cse_hud_panel(player, element, CseHudAnchor:anchor, x, y, width, height, const color[4], flags = 0,
                          const outline[4] = {0, 0, 0, 0});

/**
 * Draws a line of text.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param text      Plain UTF-8 text, cut to 127 bytes.
 * @param color     Text color.
 * @param flags     CSE_HUD_ALIGN_*, CSE_HUD_FONT_*, CSE_HUD_SHADOW,
 *                  CSE_HUD_HIDE_WHEN_DEAD.
 * @param width     Width to align within; 0 sizes the element to the text.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel, or if the text is empty.
 */
native bool:cse_hud_text(player, element, CseHudAnchor:anchor, x, y, const text[],
                         const color[4] = {255, 255, 255, 255}, flags = 0, width = 0);

/**
 * Draws an image tinted by a color.
 *
 * @note Precache plugin images with precache_generic. Built-in icons named
 *       cse/<name> need no precache.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param width     Width in HUD units.
 * @param height    Height in HUD units.
 * @param image     Game-relative .webp or .tga path, or a built-in icon name.
 * @param color     Tint; white keeps the image's colors.
 * @param flags     CSE_HUD_ADDITIVE, CSE_HUD_HIDE_WHEN_DEAD.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel, or if the image path is invalid.
 */
native bool:cse_hud_image(player, element, CseHudAnchor:anchor, x, y, width, height, const image[],
                          const color[4] = {255, 255, 255, 255}, flags = 0);

/**
 * Draws a progress bar.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param width     Width in HUD units.
 * @param height    Height in HUD units.
 * @param fraction  Filled part, 0.0 to 1.0; values outside are clamped.
 * @param color     Fill color.
 * @param track     Color of the unfilled part.
 * @param flags     CSE_HUD_VERTICAL, CSE_HUD_REVERSE, CSE_HUD_HIDE_WHEN_DEAD.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel.
 */
native bool:cse_hud_bar(player, element, CseHudAnchor:anchor, x, y, width, height, Float:fraction, const color[4],
                        const track[4] = {0, 0, 0, 128}, flags = 0);

/**
 * Draws a countdown that the client runs on its own.
 *
 * @note Calling again with the same element restarts the countdown. A client
 *       that receives the timer later gets the time left at that moment;
 *       with CSE_HUD_TIMER_BAR its bar then drains over that remaining time.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param seconds   Seconds to count down, 0.0 to 86400.0.
 * @param color     Digit or bar color.
 * @param flags     CSE_HUD_FONT_*, CSE_HUD_ALIGN_*, CSE_HUD_SHADOW,
 *                  CSE_HUD_TENTHS, CSE_HUD_TIMER_BAR, CSE_HUD_VERTICAL,
 *                  CSE_HUD_REVERSE, CSE_HUD_HIDE_WHEN_DEAD.
 * @param width     With CSE_HUD_TIMER_BAR, the bar's width; otherwise the
 *                  width to align the digits within.
 * @param height    With CSE_HUD_TIMER_BAR, the bar's height.
 * @param track     With CSE_HUD_TIMER_BAR, the color of the drained part.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel, or if seconds is out of range.
 */
native bool:cse_hud_timer(player, element, CseHudAnchor:anchor, x, y, Float:seconds,
                          const color[4] = {255, 255, 255, 255}, flags = 0, width = 0, height = 0,
                          const track[4] = {0, 0, 0, 128});

/**
 * Draws a player's Steam avatar.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param size      Width and height in HUD units.
 * @param target    Client index, 1 to 32, of the player whose avatar shows.
 * @param flags     CSE_HUD_DIM_DEAD, CSE_HUD_OUTLINE, CSE_HUD_HIDE_WHEN_DEAD.
 * @param outline   Outline color; a nonzero alpha adds CSE_HUD_OUTLINE.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel, or if target is out of range.
 */
native bool:cse_hud_avatar(player, element, CseHudAnchor:anchor, x, y, size, target, flags = CSE_HUD_DIM_DEAD,
                           const outline[4] = {0, 0, 0, 0});

/**
 * Draws a row or column of avatars for a team or for chosen players.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 * @param anchor    Screen point that x and y offset from.
 * @param x         Horizontal offset in HUD units.
 * @param y         Vertical offset in HUD units.
 * @param size      Each avatar's width and height in HUD units.
 * @param slots     Number of avatar slots, 1 to 32.
 * @param team      CseHudTeam_Terrorist or CseHudTeam_CounterTerrorist for
 *                  that team's players, or CseHudTeam_Players for the players
 *                  in the players mask.
 * @param flags     CSE_HUD_VERTICAL, CSE_HUD_REVERSE, CSE_HUD_DIM_DEAD,
 *                  CSE_HUD_NAMES, CSE_HUD_OUTLINE, CSE_HUD_HIDE_WHEN_DEAD.
 * @param players   With CseHudTeam_Players, bit (n - 1) set for player n.
 * @param outline   Outline color; a nonzero alpha adds CSE_HUD_OUTLINE.
 *
 * @return          As cse_hud_panel.
 * @error           As cse_hud_panel, or if slots or team is invalid.
 */
native bool:cse_hud_roster(player, element, CseHudAnchor:anchor, x, y, size, slots, CseHudTeam:team,
                           flags = CSE_HUD_DIM_DEAD, players = 0, const outline[4] = {0, 0, 0, 0});

/**
 * Removes an element.
 *
 * @param player    0 for the broadcast layer, or a client index.
 * @param element   Element id, 0 to 63.
 *
 * @return          True when the layer had an element with this id.
 * @error           If the player index or element id is out of range.
 */
native bool:cse_hud_remove(player, element);

/**
 * Removes every element of one layer.
 *
 * @note Player 0 clears the broadcast layer only; players' own layers and the
 *       score bar are unchanged.
 *
 * @param player    0 for the broadcast layer, or a client index.
 *
 * @return          True unless the player is not in game.
 * @error           If the player index is out of range.
 */
native bool:cse_hud_clear(player);

/**
 * Overrides the score bar's visibility and center timer.
 *
 * @note A player's own setting replaces the broadcast setting for that player
 *       until cse_hud_scorebar_reset(player).
 *
 * @param player    0 for everyone, or a client index.
 * @param mode      Whether the bar shows.
 * @param timer     What the center of the bar shows.
 * @param seconds   With CseHudTimer_Countdown, seconds to count down.
 * @param text      With CseHudTimer_Text, up to 15 bytes, e.g. "MATCH POINT".
 *
 * @return          As cse_hud_panel.
 * @error           If the player index, mode, timer or seconds is invalid.
 */
native bool:cse_hud_scorebar(player, CseHudBarMode:mode = CseHudBar_Auto, CseHudTimerMode:timer = CseHudTimer_Auto,
                             Float:seconds = 0.0, const text[] = "");

/**
 * Overrides one side of the score bar.
 *
 * @note Only the given values change; the others keep their earlier override
 *       or the client's own value. A player's own values win over the
 *       broadcast values for that player. Use cse_hud_scorebar_reset to return
 *       to the client's values.
 *
 * @param player    0 for everyone, or a client index.
 * @param side      Which side to change.
 * @param team      Team whose live counts the side shows; CseHudTeam_Auto
 *                  keeps the current team.
 * @param label     Team name, up to 31 bytes; empty keeps it.
 * @param color     {red, green, blue}; a negative red keeps it.
 * @param score     Score, 0 to 32767, or CSE_HUD_KEEP.
 * @param alive     Players alive, 0 to 32, or CSE_HUD_KEEP.
 * @param total     Team size, 0 to 32, or CSE_HUD_KEEP.
 * @param icon      Team icon path or built-in name (cse/ct, cse/t,
 *                  cse/player, cse/skull, ...); empty keeps it.
 *
 * @return          As cse_hud_panel.
 * @error           If the player index, side, team, counts or icon path is
 *                  invalid.
 */
native bool:cse_hud_scorebar_side(player, CseHudSide:side, CseHudTeam:team = CseHudTeam_Auto, const label[] = "",
                                  const color[3] = {-1, -1, -1}, score = CSE_HUD_KEEP, alive = CSE_HUD_KEEP,
                                  total = CSE_HUD_KEEP, const icon[] = "");

/**
 * Returns the score bar to the client's own values.
 *
 * @note Player 0 resets the broadcast overrides only; players' own overrides
 *       stay until reset for each player.
 *
 * @param player    0 for everyone, or a client index.
 *
 * @return          True unless the player is not in game.
 * @error           If the player index is out of range.
 */
native bool:cse_hud_scorebar_reset(player);

/**
 * Called when a player's client starts showing server HUD elements, after
 * joining or after turning the option on. Elements already set for the player
 * are sent again automatically.
 *
 * @param player    Client index.
 */
forward cse_hud_ready(player);

// Extended features.

// The numbers of these constants never change.
enum CseFeatureMode {
    CseFeature_Default = 0,
    CseFeature_Off,
    CseFeature_Allow,
    CseFeature_Require
};

enum CseFogShow {
    CseFogShow_Map = 0,
    CseFogShow_Off,
    CseFogShow_On
};

enum CseFogKind {
    CseFog_Matched = 1,
    CseFog_Free
};

/**
 * Chooses one extended feature for this map. The choice comes before the
 * server's cse_features.json, and is forgotten when the map ends.
 *
 * @note Call from plugin_precache, plugin_init or plugin_cfg. The choice is made
 *       in the first server frame of the map, or when the first player connects
 *       if that is earlier, and then stays until the next map.
 * @note While any feature is required, only players with CounterStrikeExtended
 *       can join. Bots and HLTV proxies always can.
 * @note If cse_features.json has a mistake and no earlier version of it has
 *       worked since the server started, the choice does not count: the map
 *       allows no features.
 *
 * @param name      Feature name, as in cse_features.json.
 * @param mode      CseFeature_Off: nobody uses the feature. CseFeature_Allow:
 *                  each player decides. CseFeature_Require: every player uses
 *                  it. CseFeature_Default takes the plugin's choice back, so
 *                  that cse_features.json decides.
 * @param version   Highest version of the feature that players may use. 0 is
 *                  the newest one that this module knows.
 *
 * @return          True when the choice was stored. False for a feature that
 *                  this module does not know, and once the choice for the map
 *                  has been made.
 * @error           If the mode or the version is invalid. An earlier choice
 *                  then stays.
 */
native bool:cse_set_feature(const name[], CseFeatureMode:mode, version = 0);

/**
 * Chooses the fog of this map. The choice comes before the server's
 * cse_features.json, and is forgotten when the map ends. Every player sees this
 * fog. Players with CounterStrikeExtended can see it as volumetric fog if the
 * feature volumetric_fog is allowed or required. Everybody else sees the game's
 * own flat fog, as do players who turned an allowed feature off or use OpenGL.
 *
 * @note If the feature is required, players who use OpenGL cannot join a map
 *       with free fog.
 * @note Players without CounterStrikeExtended can turn the fog off, unless the
 *       feature volumetric_fog is required, which keeps them out.
 * @note The notes of cse_set_feature about the time of the call and about a
 *       mistake in the file apply here too.
 * @note Values that are not among the parameters come from cse_features.json if
 *       it uses the same kind, otherwise from the defaults.
 *
 * @param show      CseFogShow_On: this fog. CseFogShow_Off: no fog, not even the
 *                  map's own. CseFogShow_Map: the map's own fog, if it has any.
 *                  The other parameters count only with CseFogShow_On.
 * @param kind      CseFog_Matched: distant players are about as visible as in
 *                  the game's own fog. CseFog_Free: light and shade change how
 *                  visible they are, and players without the feature see a
 *                  denser and darker flat fog.
 * @param color     Red, green and blue, 0 to 255 each.
 * @param density   Up to 0.01 for matched and 0.001 for free fog. 0.0 is the
 *                  default of the kind: 0.0005 or 0.0004.
 *
 * @return          True when the choice was stored, false once the choice for
 *                  the map has been made.
 * @error           If a parameter that counts is invalid. An earlier choice
 *                  then stays.
 */
native bool:cse_set_fog(CseFogShow:show, CseFogKind:kind = CseFog_Matched, const color[3] = {200, 190, 170}, Float:density = 0.0);

/**
 * Returns whether this map allows an extended feature. A required feature is
 * allowed too.
 *
 * @note Before the choice for the map is made, such as in plugin_init, this is
 *       still false for a feature that will be allowed. The answer is final from
 *       then on, for example in client_putinserver.
 * @note This is the server's choice. It does not tell whether a player's client
 *       has the feature or uses it.
 *
 * @param name      Feature name, as in cse_features.json.
 *
 * @return          True when the feature is allowed. False for a feature that
 *                  this module does not know.
 */
native bool:cse_feature_allowed(const name[]);

/**
 * Returns whether this map requires an extended feature. The notes of
 * cse_feature_allowed apply here too.
 *
 * @param name      Feature name, as in cse_features.json.
 *
 * @return          True when the feature is required.
 */
native bool:cse_feature_required(const name[]);

/**
 * Returns the extension level that a player's client reports. It can be used
 * from client_connect on.
 *
 * @note The client reports the level itself, so do not use it as a security check.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 *
 * @return          1 for a current CounterStrikeExtended client. 0 for other
 *                  and older clients, bots, HLTV proxies and empty slots.
 * @error           If index is out of range.
 */
native cse_client_level(index);

/**
 * Returns the version of an extended feature that a player's client uses. It is
 * final from client_putinserver on, until the player leaves or the map ends.
 *
 * @note 0 means that nothing is known, not that the player does without the
 *       feature: CounterStrikeExtended clients from before this function can use
 *       a feature and do not report it.
 * @note The client reports this itself, so do not use it as a security check.
 *
 * @param index     Client index as an integer in the range 1 to MaxClients.
 * @param name      Feature name, as in cse_features.json.
 *
 * @return          The version. 0 if the client has not reported the feature or
 *                  the map does not allow it, for other clients, bots, HLTV
 *                  proxies and empty slots, for a feature that this module does
 *                  not know, and if the message CseExt could not be registered
 *                  on this map, which the AMXX log says.
 * @error           If index is out of range.
 */
native cse_client_feature(index, const name[]);

/**
 * Sends data of an extended feature to one player, or to everybody who uses this
 * version of it. The messages of cse_send reach a player in the order in which
 * they were sent. Other clients get nothing.
 *
 * @note What the data means is up to the feature. Each version has its own
 *       format, so a feature with two versions needs two calls.
 * @note Messages wait for their turn. A player gets at most 8 KB a second, or a
 *       quarter of the player's rate if that is less. Keep them small.
 * @note Players can get messages from client_putinserver on. Use cse_keep for
 *       what players who join later need too.
 *
 * @param player    Client index, or 0 for everybody who uses this version.
 * @param name      Feature name, as in cse_features.json.
 * @param version   Version of the feature, 1 to 9.
 * @param data      One byte in each cell. Only the lowest 8 bits count.
 * @param size      Number of bytes, 0 to 16384.
 *
 * @return          True when the message waits for everybody who should get it.
 *                  False if the map does not allow this version, the player does
 *                  not use it, with 0 nobody uses it, the data is too large, the
 *                  32 KB that can wait for a player are full, or the message
 *                  CseExt could not be registered on this map, which the AMXX log
 *                  says. With 0 the players who have room still get the message.
 * @error           If the player index or the version is out of range, or the
 *                  size is negative.
 */
native bool:cse_send(player, const name[], version, const data[], size);

/**
 * Sends data of an extended feature to everybody who uses this version of it, and
 * keeps it for players who join later on this map. Each slot holds the last data
 * it was given. The module forgets everything when the map ends.
 *
 * @note Can be called from plugin_precache on. Before the map has started, true
 *       means only that the data was stored. It is lost if the map then does not
 *       allow the version, or if the message CseExt cannot be registered, which
 *       the AMXX log says.
 * @note If the data of a slot changes again before a player has got it, that
 *       player gets only the newest. The order of different slots, and of cse_keep
 *       and cse_send, can therefore differ from the order of the calls.
 * @note All slots of all features share 16384 bytes, and each used slot costs 32
 *       bytes more. One slot can therefore hold at most 16352 bytes.
 *
 * @param name      Feature name, as in cse_features.json.
 * @param version   Version of the feature, 1 to 9. Each version has its own slots.
 * @param slot      0 to 255.
 * @param data      One byte in each cell. Only the lowest 8 bits count.
 * @param size      Number of bytes. 0 empties the slot, also for players who
 *                  have its data.
 *
 * @return          True when the data was kept or the slot emptied. False if the
 *                  map does not allow this version, this module does not know the
 *                  feature, the data does not fit, or the message CseExt could not
 *                  be registered on this map, which the AMXX log says. The slot
 *                  then stays as it was.
 * @error           If the version or the slot is out of range, or the size is
 *                  negative.
 */
native bool:cse_keep(const name[], version, slot, const data[], size);
