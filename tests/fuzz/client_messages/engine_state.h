#pragma once

#include "tracked_memory.h"

// The production headers that the message handlers use, and the declarations that have no header.
#include "client.h"
#include "cdll_int.h"
#include "cl_demo.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "decals.h"
#include "delta.h"
#include "download_name_folding.h"
#include "draw.h"
#include "eiface.h"
#include "enginecallbacks.h"
#include "filesystem.h"
#include "gl_model.h"
#include "glquake.h"
#include "hashpak.h"
#include "host.h"
#include "image_consistency.h"
#include "info.h"
#include "mem.h"
#include "modinfo.h"
#include "net.h"
#include "pm_defs.h"
#include "protocol.h"
#include "render.h"
#include "server.h"
#include "sound.h"
#include "sys.h"
#include "tmessage.h"
#include "usermsg.h"
#include "vgui_intwrap2.h"
#include "vid.h"
#include "voice.h"
#include "zone.h"
#include "../common/con_nprint.h"
#include "../common/entity_types.h"
#include "../common/hltv.h"
#include "../common/triangleapi.h"
#include "../pm_shared/pm_movevars.h"
#if defined(_WIN32)
#define ASSERT_FILE L"client_messages"
#include "buildslave_assert.h"
#endif

#include <cstddef>
#include <cstdint>

void CL_CreateResourceList();
void CL_PrecacheBSPModels(const char* mapName);
void CL_TempEntInit();
void R_ClearParticles();
void SCR_EndLoadingPlaque();

namespace stand_in {
void ResetServices();
void ReadEntity(int index);
}
