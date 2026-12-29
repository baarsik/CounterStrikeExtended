// Stands in for the client library's hud.h: only what NativeSdk.cpp and the radar's line-of-sight code use of it, so
// that the tests need none of the HUD elements.
#pragma once

#include "wrect.h"
#include "cl_dll.h"
#include "global_consts.h"
#include "interface.h"

struct extra_player_info_t {
    short teamnumber;
    bool dead;
};

struct CHud {
    int m_iFOV;
    SCREENINFO m_scrinfo;
};

extern CHud gHUD;
extern extra_player_info_t g_PlayerExtraInfo[MAX_PLAYERS + 1];
