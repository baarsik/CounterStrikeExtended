"""Extract the production client functions that handle server messages and demos, without changing them."""
from pathlib import Path
import re
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
TOKENS = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', re.S)

# Definition order follows the calls. A name with "?" is a helper that older reference sources do not have.
GROUPS = [
    ('common.cpp', ['MSG_ReadBits_0', 'MSG_ReadWord', 'MSG_SkipString', 'COM_UngetToken', 'COM_Parse', 'COM_ParseLine',
                    'COM_EntsForPlayerSlots']),
    ('cl_main.cpp', ['CL_ReallocateDynamicData', 'AddStartupTiming', 'CL_AddToResourceList',
                     'CL_RemoveFromResourceList', 'CL_MoveToOnHandList', 'CL_CleanFileName',
                     'CL_ProcessFile']),
    ('cmd.cpp', ['Cmd_Argc', 'Cmd_Argv', 'Cmd_TokenizeString']),
    ('cl_parse.cpp', ['CL_EntityNum', 'CL_GetSentenceName?', 'CL_SoundMessageSentence?', 'CL_SoundMessagePrecache?',
                      'CL_ParseBaseline', 'CL_UpdateUserinfo', 'CL_ParseStaticSound', 'CL_Parse_Sound',
                      'CL_Parse_DeltaDescription', 'CL_IsStartupSequenceFile?', 'CL_CheckFile',
                      'CL_BatchResourceRequest', 'CL_CheckCRCs',
                      'CL_ParseServerInfo', 'CL_ParseConsistencyInfo', 'CL_SendConsistencyInfo']),
    ('sv_main.cpp', ['Q_stristr']),
    ('cl_parsefn.cpp', ['StuffTextIsSpace?', 'StuffTextStartsCommand?', 'StuffTextHasCommand',
                        'StuffTextHasArgumentCommand?', 'ValidStuffText',
                        'CL_LeaveServer?', 'CL_Parse_StuffText', 'CL_Parse_Director', 'CL_Parse_LightStyle',
                        'CL_Parse_Pings',
                        'IsPlainDirectoryName?', 'CL_Set_ServerExtraInfo', 'CL_FindEmptyEvent', 'CL_FindUnreliableEvent',
                        'CL_QueueEvent']),
    ('download.cpp', ['IsReservedFileUsable', 'CL_UseReservedHTTPDownload']),
    ('cl_ents.cpp', ['CL_IsPlayerIndex', 'CL_SetPacketFlag', 'CL_ClearPacket', 'CL_ParseDeltaHeader',
                     'CL_FlushEntityPacket', 'CL_ReservePacketEntity?', 'CL_ParsePacketEntities',
                     'CL_ParseClientdata', 'CL_AddStateToEntlist', 'CL_SetUpPlayerPrediction',
                     'CL_SetSolidPlayers']),
    ('cl_pred.cpp', ['CL_RunUsercmd']),
    ('cl_tent.cpp', ['CL_ParseTextMessage']),
    ('cl_demo.cpp', ['CL_DemoCopyFileChunk']),
    ('tmessage.cpp', ['SetDemoMessage']),
    ('cdll_int.cpp', ['COM_ParseFile']),
]


def function(source, name, path):
    optional = name.endswith('?')
    name = name.rstrip('?')
    pattern = r'^(?!return\b|else\b|Note\b)[A-Za-z_][^\n;=()]*\b' + name + r'\([^;{]*\)\s*\{'
    matches = list(re.finditer(pattern, source, re.M))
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


# The message buffers and the bit reader and writer share file-scope state, so keep that part whole.
common = (ENGINE / 'common.cpp').read_text(encoding='cp1252')
start = common.index('int msg_readcount;')
state = common[start:common.index('static constexpr int NUM_SAFE_ARGVS')]
start = common.index('void SZ_Clear(')
messages = common[start:common.index('int LongNoSwap(')]
delta = (ENGINE / 'delta.cpp').read_text(encoding='cp1252')
fieldTypes = '\n'.join(re.findall(r'^#define DT_\w+[^\n]*', delta, re.M))
(OUTPUT / 'messages.inc').write_text('\n\n'.join([fieldTypes, state, messages]))

# File-scope limits, types and state that the functions use.
DECLARATIONS = {
    'tmessage.cpp': [r'^constexpr [^;{]*;',
                     r'^char gNetworkTextMessageBuffer.*?^client_textmessage_t gNetworkTextMessage\[.*?\} \};'],
    'cl_main.cpp': [r'^#define MAX_STARTUP_TIMINGS \d+',
                    r'^typedef struct\n\{\n\tconst char\* name;\n.*?^int g_iCurrentTiming[^;]*;'],
    'cmd.cpp': [r'^int cmd_argc;.*?^char\* cmd_args;'],
    'cl_parse.cpp': [r'^constexpr [^;{]*;'],
    'cl_parsefn.cpp': [r'^constexpr [^;{]*;', r'^#define PING_\w+[^\n]*',
                        r'^#define STEAMLOGINFAILURE_NONE\b[^\n]*'],
    'cl_ents.cpp': [r'^#define MAX_PACKET_ENTITIES \d+',
                    r'^typedef struct\n\{\n\tint movetype;.*?^static predicted_player [^;]*;'],
    'cl_pred.cpp': [r'^static int g_lastground[^;]*;'],
    'cl_demo.cpp': [r'^#define DEMO_STARTUP.*?^#pragma pack\( pop \)', r'^constexpr [^;{]*;',
                    r'^char gDemoMessageBuffer.*?^\};'],
}

parts = []
for path, names in GROUPS:
    source = (ENGINE / path).read_text(encoding='cp1252')
    for pattern in DECLARATIONS.get(path, []):
        parts += re.findall(pattern, source, re.M | re.S)
    parts += [function(source, name, path) for name in names]
(OUTPUT / 'client.inc').write_text('\n\n'.join(part for part in parts if part) + '\n')

# The functions that join_tests.cpp adds, and the user messages that the engine itself handles.
JOIN_GROUPS = [
    ('common.cpp', ['SZ_HasSpace']),
    ('cl_parse.cpp', ['DispatchUserMsg', 'AddNewUserMsg', 'HookServerMsg', 'CL_ClearResourceList',
                      'CL_ClearResourceLists']),
    ('cl_main.cpp', ['CL_ClearClientState', 'CL_RegisterResources']),
]
parts = ['static UserMsg* gClientUserMsgs;']
for path, names in JOIN_GROUPS:
    source = (ENGINE / path).read_text(encoding='cp1252')
    parts += [function(source, name, path) for name in names]
source = (ENGINE / 'cdll_int.cpp').read_text(encoding='cp1252')
hooks = re.findall(r'^\s*HookServerMsg\( [^;]*;', source, re.M)
parts.append('void HookEngineMessages()\n{\n' + '\n'.join(hooks) + '\n}')
(OUTPUT / 'join.inc').write_text('\n\n'.join(parts) + '\n')

# The command registrations with their flags, as data.
source = (ENGINE / 'cl_main.cpp').read_text(encoding='cp1252')
pattern = r'^\s*Cmd_AddCommand(?:WithFlags)?\( "([^"]+)", \w+(?:, ([\w |]+))? \);'
commands = [f'    {{"{name}", {flags or 0}}},' for name, flags in re.findall(pattern, source, re.M)]
(OUTPUT / 'commands.inc').write_text('\n'.join(commands) + '\n')
