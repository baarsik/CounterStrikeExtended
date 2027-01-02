#pragma once

// The production headers, and the engine declarations that have no header.
#include "client.h"
#include "cdll_int.h"
#include "cl_demo.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "delta.h"
#include "download_name_folding.h"
#include "filesystem.h"
#include "eiface.h"
#include "gl_model.h"
#include "hashpak.h"
#include "host.h"
#include "http_download_steam.h"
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
#include "unicode_strtools.h"
#include "usermsg.h"
#include "vgui_intwrap2.h"
#include "zone.h"
#include "../common/hltv.h"
#include "../common/legacy_float_to_int.h"
#if defined(_WIN32)
#define ASSERT_FILE L"client_messages"
#include "buildslave_assert.h"
#endif

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

extern playermove_t g_clmove;
extern local_state_t spectatorState;
extern double parsecounttime;
extern double g_flLatency;
extern cvar_t cl_solid_players;
extern cvar_t cl_needinstanced;
extern int cszrawsentences;

void DELTA_Init();
void DELTA_FreeDescription( delta_t** description );
void Steam_UpdateRichPresence();
void R_KillDeadBeams( int entity );
void SCR_EndLoadingPlaque();
void CL_ComputePlayerOrigin( cl_entity_t* entity );
void CL_ResetFrameStats( frame_t* frame );
void CL_ProcessPacket( frame_t* frame );
qboolean CL_CheckGameDirectory( char* gameDirectory );
qboolean CL_IsPlayerIndex( int index );
// Older reference sources do not have the header of these four, and some pass no fog line.
void CL_SetCsePolicy( const char* text, const char* fogLine = "" );
const char* CL_CseLeaveReason();
void CL_SetCseServerinfo( const char* info );
void CL_AllowAllCseFeatures();
void CL_RegisterCustomization( resource_t* resource );

bool IsReservedFileUsable( const std::string& gamePath, const std::string& dataPath );
std::string CurrentServerMapName();

// Stands for the HTTP downloads of the engine.
struct DownloadManagerFixture {
    DownloadManagerFixture& Client() {
        return *this;
    }

    http_download::ReserveResult SettleReserve( const std::string& gamePath );
    void UnmarkMap( const std::string& serverMapName );
};
extern DownloadManagerFixture TheDownloadManager;

// Observations and controls of the stand-ins in engine.cpp.
namespace fixture {
// The engine leaves the message through a long jump in these two cases.
struct HostError : std::runtime_error {
    using std::runtime_error::runtime_error;
};
struct HostEndGame : std::runtime_error {
    using std::runtime_error::runtime_error;
};

extern std::vector<std::string> sounds;
extern vec3_t soundOrigin;
extern std::vector<std::string> requests;
extern std::vector<int> fragments;
extern std::vector<std::string> gameDirectories;
extern std::map<std::string, std::vector<byte>> files;
extern int directorBytes;
extern int registrations;
extern CRC32_t mapChecksum;
// Files that an HTTP download holds in reserve. An empty one is damaged.
extern std::map<std::string, std::vector<byte>> reservedFiles;
extern std::vector<std::string> unmarkedMaps;
// Whether the server has files for HTTP, and those that wait for it. A download always works.
extern bool httpDownloads;
extern std::vector<std::string> httpQueue;
extern int packets;
extern int movePlayer;
extern int moveHull;
extern model_t* model;
extern bool serverActive;
extern std::vector<std::string> serverinfos;
extern std::vector<std::string> policies;
extern std::vector<std::string> fogLines;
// What the features of the engine answer after the next policy. Empty means that the client stays.
extern std::string leaveReason;
extern std::string disconnectTitle;
extern std::vector<std::string> disconnectTexts;
extern int allowAllCalls;
// The folder of the game that runs.
extern std::string gameDirectory;
extern std::vector<std::string> serverCommands;
}
