#include <amxmodx>
#include <csextended>

// Zombie HUD: the score bar's sides become HUMANS (CTs) and ZOMBIES (Terrorists),
// and each zombie sees how many humans they infected. This example treats a
// Terrorist killing a CT as an infection; a zombie mod would call
// AddInfection from its own infection event instead.
//
// Custom icons work the same way as the built-in ones: precache_generic the
// .webp or .tga in plugin_precache and pass its path.

// Own-layer element id.
enum {
    ElementInfections = 0
};

const TeamTerrorist = 1;
const TeamCounterTerrorist = 2;
// Offset of the infection counter from the bottom-left corner.
const CounterX = 16;
const CounterY = -72;

new const HumanColor[3] = {90, 170, 255};
new const ZombieColor[3] = {120, 220, 60};
new const InfectionColor[4] = {120, 220, 60, 255};

new g_infections[MAX_PLAYERS + 1];

public plugin_init() {
    register_plugin("CSE HUD Zombie", "1.0.0", "CounterStrikeExtended");
    register_event("DeathMsg", "OnDeath", "a");

    cse_hud_scorebar_side(0, CseHudSide_Left, CseHudTeam_CounterTerrorist, "HUMANS", HumanColor, .icon = "cse/player");
    cse_hud_scorebar_side(0, CseHudSide_Right, CseHudTeam_Terrorist, "ZOMBIES", ZombieColor, .icon = "cse/skull");
}

public client_putinserver(id) {
    g_infections[id] = 0;
}

public client_disconnected(id) {
    g_infections[id] = 0;
}

public cse_hud_ready(player) {
    UpdateCounter(player);
}

public OnDeath() {
    new killer = read_data(1);
    new victim = read_data(2);
    if (killer < 1 || killer > MaxClients || killer == victim || !is_user_connected(killer)) {
        return;
    }
    if (get_user_team(killer) == TeamTerrorist && get_user_team(victim) == TeamCounterTerrorist) {
        AddInfection(killer);
    }
}

AddInfection(id) {
    g_infections[id]++;
    if (!UpdateCounter(id) && !is_user_bot(id)) {
        // Stock clients: an ordinary HUD message.
        set_hudmessage(InfectionColor[0], InfectionColor[1], InfectionColor[2], 0.02, 0.85, 0, 0.0, 3.0, 0.1, 0.5, -1);
        show_hudmessage(id, "Infections: %d", g_infections[id]);
    }
}

// Returns true when the player's client draws the counter.
bool:UpdateCounter(id) {
    new text[32];
    formatex(text, charsmax(text), "Infections: %d", g_infections[id]);
    return cse_hud_text(id, ElementInfections, CseHudAnchor_BottomLeft, CounterX, CounterY, text, InfectionColor,
                        CSE_HUD_FONT_LARGE | CSE_HUD_SHADOW);
}
