#pragma once

// Movement restrictions that ReGameDLL folds into clientdata_t::iuser3 from the player's pev->iuser3.
// Values match PLAYER_PREVENT_* in ReGameDLL's dlls/cdll_dll.h. Stock servers never set these bits.
#define PLAYER_PREVENT_DUCK  (1 << 4)
#define PLAYER_PREVENT_CLIMB (1 << 5)
#define PLAYER_PREVENT_JUMP  (1 << 6)
#define PLAYER_PREVENT_DDUCK (1 << 7)
