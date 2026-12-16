#pragma once

#include "match_hud_model.h"

#include <array>
#include <optional>

// Screen pixels the spectator bands cover at the top and bottom of the screen, or zero when not spectating. The
// bands are VGUI panels drawn over the HUD, so the match bar and server elements anchored to those edges stay clear
// of them, as the kill feed and chat do.
int SpectatorTopInset();
int SpectatorBottomInset();

// The match bar at the top of the screen: team scores, players alive and the round or bomb timer. It needs no
// server support; servers running the csextended module can restyle it through CHudServerElements.
class CHudMatchBar : public CHudBase {
public:
    int Init() override;
    int VidInit() override;
    int Draw(float time) override;
    void Reset() override;
    void InitHUDData() override;
    // Reads the server's rules as they arrive.
    void Think() override;

    // Game messages the bar follows. They are forwarded by the handlers that own the messages.
    void OnBombPlanted();
    void OnRoundTime(int seconds);
    void OnTeamScore(const char* team, int score);
    void OnTextMessage(const char* text);
    void OnLocalBarTime(int seconds);

    // Server overrides from the CseHud message, and their removal when the server or the player turns them off.
    void SetServerBar(const cse::hud::BarState& bar);
    void SetServerSide(const cse::hud::SideState& side);
    void SetServerBomb(const cse::hud::BombState& bomb);
    void ClearServerOverrides();

    // Whether the bar draws the round timer this frame, so the stock timer at the bottom stays hidden.
    bool DrawsRoundTimer() const {
        return m_bDrawsRoundTimer;
    }

private:
    void RequestRules();
    // Starts the local defuse line once both its progress bar and the game's "Defusing" notice have arrived.
    void ConfirmLocalDefuse();
    void DrawBar(float time, const cse::matchhud::SideView& left, const cse::matchhud::SideView& right);
    void DrawBombOnly(float time);

    cse::matchhud::BombClock m_bomb;
    std::array<int, 3> m_teamScores{};
    std::optional<cse::hud::BarState> m_serverBar;
    std::array<std::optional<cse::hud::SideState>, 2> m_serverSides;
    float m_flServerTimerEnd{};
    float m_flNextRulesQuery{};
    // When InitHUD last arrived, on the monotonic clock.
    double m_flHudInitTime{};
    // HUD times of the last "Defusing" notice and of a progress bar waiting for one; negative when none.
    float m_flDefuseNotice{-1.0f};
    float m_flPendingBarTime{-1.0f};
    int m_iPendingBarSeconds{};
    bool m_bDrawsRoundTimer{};
};

// Panels, text, images, bars, timers, avatars and rosters that a server running the csextended module places on
// the HUD with the CseHud message, while the player keeps cl_cse_server_hud on.
class CHudServerElements : public CHudBase {
public:
    int Init() override;
    int VidInit() override;
    int Draw(float time) override;
    void InitHUDData() override;
    // Notices changes to cl_cse_server_hud and reports them to the server.
    void Think() override;

    int MsgFunc_CseHud(const char* name, int size, void* buffer);

private:
    struct Live {
        cse::hud::Element element;
        // When the element arrived, and for timers the full time they count down from.
        float received{};
        float length{};
    };

    void Clear();
    bool Enabled() const;
    void DrawElement(const Live& live, float time, int scale);

    std::array<std::optional<Live>, cse::hud::kMaxElements> m_elements;
};
