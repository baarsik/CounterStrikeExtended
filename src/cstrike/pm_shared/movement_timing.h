#pragma once

// Engine-owned prediction callback value for the negotiated upstream movement version.
#define CSE_REGAMEDLL_MOVEMENT_KEY "_cse_regamedll_pmove"
#define CSE_REGAMEDLL_MOVEMENT_VERSION "1.0"

// Server physics info value carrying ReGameDLL's mp_stamina_restore_rate. A positive rate scales the
// landing slowdown by command duration, so prediction must apply the same scaling.
// Keep in sync with CSE_SyncStaminaRestoreRate in cstrike/regamedll/cse.patch.
#define CSE_STAMINA_RESTORE_RATE_KEY "_cse_srr"
