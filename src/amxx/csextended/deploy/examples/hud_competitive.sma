#include <amxmodx>
#include <csextended>

// Competitive HUD: each team's five avatars beside the score bar, and the bar's
// center shows HALF TIME or MATCH POINT during the freeze time of those rounds.

// Broadcast element ids.
enum {
    ElementCtRoster = 0,
    ElementTRoster
};

const AvatarSize = 32;
const RosterSlots = 5;
// Horizontal distance from the top center to each roster's center, clear of the score bar.
const RosterOffset = 230;
const RosterTop = 4;

new const RosterOutline[4] = {0, 0, 0, 160};

new g_maxRounds;
new g_ctScore;
new g_tScore;

public plugin_init() {
    register_plugin("CSE HUD Competitive", "1.0.0", "CounterStrikeExtended");
    register_event("TeamScore", "OnTeamScore", "a");
    register_event("HLTV", "OnNewRound", "a", "1=0", "2=0");
    register_logevent("OnRoundStart", 2, "1=Round_Start");
    g_maxRounds = get_cvar_pointer("mp_maxrounds");

    // CTs on the left, filling toward the bar; Terrorists on the right.
    cse_hud_roster(0, ElementCtRoster, CseHudAnchor_Top, -RosterOffset, RosterTop, AvatarSize, RosterSlots,
                   CseHudTeam_CounterTerrorist, CSE_HUD_DIM_DEAD | CSE_HUD_REVERSE, 0, RosterOutline);
    cse_hud_roster(0, ElementTRoster, CseHudAnchor_Top, RosterOffset, RosterTop, AvatarSize, RosterSlots,
                   CseHudTeam_Terrorist, CSE_HUD_DIM_DEAD, 0, RosterOutline);
}

public OnTeamScore() {
    new team[16];
    read_data(1, team, charsmax(team));
    new score = read_data(2);
    if (equal(team, "CT")) {
        g_ctScore = score;
    } else if (equal(team, "TERRORIST")) {
        g_tScore = score;
    }
}

public OnNewRound() {
    new maxRounds = g_maxRounds ? get_pcvar_num(g_maxRounds) : 0;
    if (maxRounds < 2) {
        cse_hud_scorebar(0);
        return;
    }
    // A team that wins half of mp_maxrounds plus one takes the match.
    new half = maxRounds / 2;
    if (g_ctScore == half || g_tScore == half) {
        ShowBanner("MATCH POINT");
    } else if (g_ctScore + g_tScore == half) {
        ShowBanner("HALF TIME");
    } else {
        cse_hud_scorebar(0);
    }
}

public OnRoundStart() {
    // Back to the round timer once the freeze time ends.
    cse_hud_scorebar(0);
}

ShowBanner(const text[]) {
    cse_hud_scorebar(0, CseHudBar_Show, CseHudTimer_Text, 0.0, text);

    // Stock clients do not draw the score bar; tell them in the center of the screen.
    for (new id = 1; id <= MaxClients; id++) {
        if (is_user_connected(id) && !is_user_bot(id) && !is_user_hltv(id) && !cse_hud_supported(id)) {
            client_print(id, print_center, "%s", text);
        }
    }
}
