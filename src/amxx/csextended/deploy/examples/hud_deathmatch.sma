#include <amxmodx>
#include <csextended>

// Deathmatch HUD: each player's kill counter, a leaderboard of the three best
// players at the left edge, and a draining respawn bar while a player is dead. The
// respawn itself is left to the deathmatch plugin; set cse_dm_respawn_time to
// its delay.

// Own-layer element ids.
enum {
    ElementKills = 0,
    ElementRespawnBar,
    ElementRespawnLabel
};

// Broadcast element ids; the leaderboard lines follow the title.
enum {
    ElementBoardPanel = 0,
    ElementBoardTitle,
    ElementBoardFirstLine
};

// The leaderboard hangs from the left edge's midpoint, below the radar in the
// top-left corner and above the status icons; each line is centered on its row.
// It hides while a player is dead, when the spectator view moves the radar down
// over it and the respawn bar matters more.
const BoardLines = 3;
const BoardX = 16;
const BoardCenterY = -88;
const BoardWidth = 220;
const BoardPadding = 8;
const BoardLineHeight = 18;
const BoardHeight = BoardPadding * 2 + BoardLineHeight * (BoardLines + 1);
const BoardTop = BoardCenterY - BoardHeight / 2;
const KillsX = -24;
const KillsY = -96;
const RespawnBarWidth = 240;
const RespawnBarHeight = 8;
const RespawnBarY = -140;
const RespawnLabelY = -156;

new const White[4] = {255, 255, 255, 255};
new const TitleColor[4] = {255, 180, 60, 255};
new const BoardColor[4] = {0, 0, 0, 140};
new const RespawnColor[4] = {255, 180, 60, 255};
new const RespawnTrack[4] = {0, 0, 0, 160};

new g_kills[MAX_PLAYERS + 1];
new g_respawnTime;

public plugin_init() {
    register_plugin("CSE HUD Deathmatch", "1.0.0", "CounterStrikeExtended");
    register_event("DeathMsg", "OnDeath", "a");
    register_event("ResetHUD", "OnSpawn", "be");
    g_respawnTime = register_cvar("cse_dm_respawn_time", "3.0");

    cse_hud_panel(0, ElementBoardPanel, CseHudAnchor_Left, BoardX, BoardCenterY, BoardWidth, BoardHeight,
                  BoardColor, CSE_HUD_GLASS | CSE_HUD_HIDE_WHEN_DEAD);
    cse_hud_text(0, ElementBoardTitle, CseHudAnchor_Left, BoardX + BoardPadding, BoardRowY(0), "TOP FRAGGERS",
                 TitleColor, CSE_HUD_FONT_SMALL | CSE_HUD_SHADOW | CSE_HUD_HIDE_WHEN_DEAD);
    UpdateLeaderboard(0);
}

public client_putinserver(id) {
    g_kills[id] = 0;
}

public client_disconnected(id) {
    g_kills[id] = 0;
    UpdateLeaderboard(id);
}

public cse_hud_ready(player) {
    UpdateKills(player);
}

public OnDeath() {
    new killer = read_data(1);
    new victim = read_data(2);
    if (killer >= 1 && killer <= MaxClients && killer != victim && is_user_connected(killer)) {
        g_kills[killer]++;
        if (!UpdateKills(killer) && !is_user_bot(killer)) {
            set_hudmessage(255, 255, 255, 0.85, 0.85, 0, 0.0, 2.0, 0.1, 0.3, -1);
            show_hudmessage(killer, "Kills: %d", g_kills[killer]);
        }
        UpdateLeaderboard(0);
    }
    if (victim >= 1 && victim <= MaxClients && !is_user_bot(victim)) {
        ShowRespawn(victim);
    }
}

public OnSpawn(id) {
    cse_hud_remove(id, ElementRespawnBar);
    cse_hud_remove(id, ElementRespawnLabel);
}

// Returns true when the player's client draws the counter.
bool:UpdateKills(id) {
    new text[32];
    formatex(text, charsmax(text), "KILLS %d", g_kills[id]);
    return cse_hud_text(id, ElementKills, CseHudAnchor_BottomRight, KillsX, KillsY, text, White,
                        CSE_HUD_FONT_LARGE | CSE_HUD_SHADOW);
}

ShowRespawn(id) {
    new Float:delay = get_pcvar_float(g_respawnTime);
    if (delay <= 0.0) {
        return;
    }
    if (cse_hud_timer(id, ElementRespawnBar, CseHudAnchor_Bottom, 0, RespawnBarY, delay, RespawnColor,
                      CSE_HUD_TIMER_BAR, RespawnBarWidth, RespawnBarHeight, RespawnTrack)) {
        cse_hud_text(id, ElementRespawnLabel, CseHudAnchor_Bottom, 0, RespawnLabelY, "RESPAWNING", White,
                     CSE_HUD_ALIGN_CENTER | CSE_HUD_FONT_SMALL | CSE_HUD_SHADOW);
    } else {
        client_print(id, print_center, "Respawning in %.0f seconds", delay);
    }
}

// Vertical offset of a leaderboard row's middle; row 0 is the title.
BoardRowY(row) {
    return BoardTop + BoardPadding + BoardLineHeight * row + BoardLineHeight / 2;
}

// Writes the three players with the most kills, leaving out a player who is leaving.
UpdateLeaderboard(leaving) {
    new players[MAX_PLAYERS];
    new count;
    get_players(players, count, "h");
    new bool:listed[MAX_PLAYERS + 1];

    for (new line = 0; line < BoardLines; line++) {
        new best = 0;
        for (new i = 0; i < count; i++) {
            new id = players[i];
            if (id != leaving && !listed[id] && (best == 0 || g_kills[id] > g_kills[best])) {
                best = id;
            }
        }

        new element = ElementBoardFirstLine + line;
        if (best == 0) {
            cse_hud_remove(0, element);
            continue;
        }
        listed[best] = true;

        new name[MAX_NAME_LENGTH];
        get_user_name(best, name, charsmax(name));
        new text[64];
        formatex(text, charsmax(text), "%d. %s  %d", line + 1, name, g_kills[best]);
        cse_hud_text(0, element, CseHudAnchor_Left, BoardX + BoardPadding, BoardRowY(line + 1), text, White,
                     CSE_HUD_FONT_SMALL | CSE_HUD_SHADOW | CSE_HUD_HIDE_WHEN_DEAD, BoardWidth - BoardPadding * 2);
    }
}
