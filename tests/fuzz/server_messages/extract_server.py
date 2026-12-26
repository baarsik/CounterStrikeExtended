"""Extract the production functions that the message handlers call in files that are too large to compile whole."""
from pathlib import Path
import re
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
# The script of the server tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'native' / 'server_hardening'))
sys.dont_write_bytecode = True
from extract import function  # noqa: E402

GROUPS = [
    ('host.cpp', ['SV_DropClient', 'SV_ClientPrintf', 'SV_BroadcastPrintf']),
    ('sv_main.cpp', [
        'Q_stristr', 'IsSafeFileToDownload', 'SV_SendUserReg', 'SV_ClearPacketEntities', 'SV_LookupDelta',
        'SV_PropagateCustomizations', 'SV_IsSteamAccount', 'SV_HashPlayerIdentity', 'SV_FullClientUpdate',
        'SV_SendReliableDatagram', 'SV_ReserveReliableDatagram', 'SV_BroadcastClientUpdate', 'SV_SetMoveVars',
        'SV_WriteMovevarsToClient', 'SV_WriteClientdataToMessage', 'SV_WriteDeltaDescriptionsToClient',
        'SV_SendServerinfo', 'SV_New_f', 'SV_SendResources', 'SV_SendRes_f', 'SV_WriteSpawn', 'SV_Spawn_f',
        'SV_BeginFileDownload_f', 'SV_FlushRedirect', 'SV_Drop_f', 'SV_CalcPing', 'SV_CheckUpdateRate',
        'SV_ReplaceUnsafeNameCharacters', 'SV_FinishTruncatedName', 'SV_ExtractFromUserinfo',
        'SV_UpdateToReliableMessages', 'SV_WriteDeltaHeader', 'SV_InvokeCallback', 'SV_FindBestBaseline',
        'SV_CreatePacketEntities', 'SV_EmitPings', 'SV_WriteEntitiesToClient', 'SV_SendClientMessages',
        'SV_ProcessFile', 'SV_CountPlayers']),
    ('host_cmd.cpp', [
        'Host_BroadcastPauseState', 'Host_TogglePause_f', 'Host_Pause_f', 'Host_Unpause_f', 'Host_Status_Printf',
        'Host_Status_f', 'Host_Ping_f', 'Host_SetInfo_f', 'Host_God_f', 'Host_Notarget_f', 'Host_Fly_f',
        'Host_Kill_f']),
    ('sv_main.cpp', ['Host_Kick_f']),
    ('tmessage.cpp', ['TrimSpace']),
]
# File-scope state that the functions of sv_main.cpp share.
DECLARATIONS = {
    'sv_main.cpp': [r'^#if defined\(_WIN32\)\nconstexpr char kDuplicatePlayerNameFormat.*?^#endif',
                    r'^char outputbuf\[\d+\];', r'^constexpr char DEFAULT_MAX_UPDATE_RATE[^\n]*',
                    r'^constexpr int SERVER_PING_MAXIMUM_SAMPLES.*?SERVER_PING_INTEGER_LIMIT[^\n]*',
                    r'^typedef struct delta_info_s.*?g_peventdelta;'],
}

sources = {path: (ENGINE / path).read_text(encoding='cp1252') for path, _ in GROUPS}
parts = []
for path, patterns in DECLARATIONS.items():
    parts += [re.search(pattern, sources[path], re.M | re.S).group() for pattern in patterns]
parts += re.findall(r'^cvar_t \w+ = \{ [^\n]*\};', sources['sv_main.cpp'], re.M)
bodies = [function(sources[path], name, path) for path, names in GROUPS for name in names]
# A declaration of each comes first, so that the order does not matter.
parts += [body[:body.index('{')].rstrip() + ';' for body in bodies]
(OUTPUT / 'server_functions.inc').write_text('\n\n'.join(parts + bodies) + '\n')
