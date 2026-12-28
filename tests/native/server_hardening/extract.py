"""Extract the production server functions that handle remote input, without changing them."""
from pathlib import Path
import re
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
TOKENS = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', re.S)

# Definition order follows the calls. A name with "?" is a helper that older reference sources do not have.
GROUPS = [
    ('common.cpp', ['Info_Serverinfo', 'SZ_Clear', 'SZ_HasSpace?', 'SZ_GetSpace', 'SZ_Write', 'MSG_WriteByte',
                    'MSG_WriteChar', 'MSG_WriteShort',
                    'MSG_WriteLong', 'MSG_WriteFloat', 'MSG_WriteCoord', 'MSG_WriteHiresAngle', 'MSG_WriteString', 'MSG_WriteBuf', 'MSG_ReadByte', 'MSG_ReadChar',
                    'MSG_ReadShort', 'MSG_ReadLong', 'MSG_ReadBuf', 'MSG_ReadString', 'COM_Parse']),
    ('tmessage.cpp', ['TrimSpace']),
    ('net_ws.cpp', ['NET_CompareAdr', 'NET_CompareBaseAdr']),
    ('sv_log.cpp', ['Log_CopySingleLine?']),
    ('sv_upld.cpp', ['SV_RemoveFromResourceList', 'SV_AddToResourceList', 'SV_ClearResourceList',
                     'SV_MoveToOnHandList', 'SV_ClearResourceLists', 'SV_BatchUploadRequest', 'SV_ParseResourceList',
                     'SV_CreateCustomizationList', 'SV_Customization', 'SV_RegisterResources', 'SV_UploadComplete',
                     'SV_RequestMissingResourcesFromClients']),
    ('sv_main.cpp', [
        'SV_ValidClientMulticast', 'RegUserMsg', 'SV_IsSteamAccount?', 'SV_HashPlayerIdentity?',
        'SV_FullClientUpdate', 'SV_SendReliableDatagram?', 'SV_ReserveReliableDatagram?',
        'SV_BroadcastClientUpdate?', 'SV_UpdateToReliableMessages', 'SV_SendClientMessages',
        'SV_WriteSpawn', 'SV_Spawn_f', 'SV_BeginFileDownload_f',
        'SV_FlushRedirect', 'SV_AddFailedRcon', 'SV_CheckRconFailure', 'SV_CheckChallenge', 'SV_Rcon_Validate',
        'SV_Rcon', 'SV_AddResource', 'SV_CreateResourceList', 'SV_CreateGenericResources', 'SV_RejectConnection',
        'SV_ReplaceUnsafeNameCharacters?', 'SV_FinishTruncatedName?', 'SV_CheckForDuplicateNames',
        'SV_CheckUserInfo', 'SV_ExtractFromUserinfo', 'SV_RandomChallenge?', 'SVC_GetChallenge',
        'SV_BroadcastCommand', 'SV_BroadcastServerinfo?', 'SV_Serverinfo_f', 'SV_ReleaseRefusedClient?', 'SV_ConnectClient', 'StringToFilter']),
    ('sv_user.cpp', ['SV_ParseVoiceData', 'SV_ExecuteClientMessage', 'SV_EstablishTimeBase', 'SV_LimitDroppedCommands?',
                    'SV_ParseMove']),
    ('host_cmd.cpp', ['Host_BroadcastPauseState?', 'Host_TogglePause_f', 'Host_Status_Printf', 'Host_Status_f',
                     'Host_BroadcastServerSay', 'Host_Say_f']),
    ('pr_cmds.cpp', ['WriteDest_Parm', 'PF_MessageEnd_I', 'PF_ambientsound_I', 'PF_setview_I', 'PF_lightstyle_I', 'QueryClientCvarValue',
                     'QueryClientCvarValue2']),
    ('cvar.cpp', ['Cvar_WriteQuotedValue?', 'Cvar_WriteVariables']),
    ('keys.cpp', ['Key_SetBinding']),
    ('world.cpp', ['SV_HullPointContents', 'SV_RecursiveHullCheck']),
]


# File-scope state that the functions share.
DECLARATIONS = {
    'sv_main.cpp': [
        r'^#if defined\(_WIN32\)\nconstexpr char kDuplicatePlayerNameFormat.*?^#endif',
        r'^typedef struct\n\{\n\tqboolean active;[^}]*\} rcon_failure_t;.*?^static rcon_failure_t [^;]*;',
        r'^typedef struct\n\{\n\tnetadr_t adr;[^}]*\} challenge_t;.*?^static challenge_t [^;]*;',
        r'^char outputbuf\[\d+\];',
    ],
    'common.cpp': [
        r'^char serverinfo\[[^\]]*\];',
        r'^static qboolean s_com_token_unget;',
        r'^static constexpr int MESSAGE_READ_ERROR[^;]*;',
        r'^static constexpr int MESSAGE_STRING_BUFFER_SIZE[^;]*;',
    ],
    'sv_user.cpp': [
        r'^typedef struct clc_func_s\n\{[^}]*\} clc_func_t;',
        r'^extern const clc_func_t sv_clcfuncs\[[^;]*;',
    ],
    'pr_cmds.cpp': [r'^static byte gMsgData\[.*?^static vec3_t gMsgOrigin;'],
}


def function(source, name, path):
    optional = name.endswith('?')
    name = name.rstrip('?')
    matches = list(re.finditer(r'^(?!return\b|else\b)[A-Za-z_][^\n;=()]*\b' + name + r'\([^;{]*\)\s*\{', source, re.M))
    if optional and not matches:
        return ''
    if len(matches) != 1:
        raise ValueError(f'{path}: expected one definition of {name}, found {len(matches)}')
    depth = 0
    for token in TOKENS.finditer(source, matches[0].end() - 1):
        depth += (token[0] == '{') - (token[0] == '}')
        if depth == 0:
            return source[matches[0].start():token.end()]
    raise ValueError(f'{path}: unterminated {name}')


parts = []
for path, names in GROUPS:
    source = (ENGINE / path).read_text(encoding='cp1252')
    if path in ('sv_main.cpp', 'pr_cmds.cpp'):
        parts += re.findall(r'^constexpr (?!char kDuplicatePlayerNameFormat)[^;{]*;', source, re.M)
    for pattern in DECLARATIONS.get(path, []):
        parts.append(re.search(pattern, source, re.M | re.S).group())
    parts += [function(source, name, path) for name in names]

# Keep the whole information-string implementation, without its includes.
info = (ENGINE / 'info.cpp').read_text(encoding='cp1252')
(OUTPUT / 'info.inc').write_text(re.sub(r'^#include "[^"]+"\n', '', info, flags=re.M))
(OUTPUT / 'server.inc').write_text('\n\n'.join(part for part in parts if part) + '\n')

# The command registrations with their flags, as data.
commands = []
for path in ('sv_main.cpp', 'host_cmd.cpp'):
    source = (ENGINE / path).read_text(encoding='cp1252')
    registration = r'^\s*Cmd_AddCommand(?:WithFlags)?\( "([^"]+)", \w+(?:, ([\w |]+))? \);'
    for name, flags in re.findall(registration, source, re.M):
        commands.append(f'    {{"{name}", {flags or 0}}},')
(OUTPUT / 'commands.inc').write_text('\n'.join(commands) + '\n')
