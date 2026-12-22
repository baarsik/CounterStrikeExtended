"""Copy production Half-Life client functions that read server data into one include file."""
from pathlib import Path
import re
import sys

root, output = map(Path, sys.argv[1:])
TOKENS = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', re.S)


def read(path):
    return (root / 'src' / path).read_bytes().decode('latin1')


def body(source, signature):
    start = source.rfind('\n', 0, source.index(signature)) + 1
    depth = 0
    opening = source.index('{', start)
    for token in TOKENS.finditer(source, opening):
        if token[0] == '{':
            depth += 1
        elif token[0] == '}':
            depth -= 1
            if depth == 0:
                return source[start:token.end()] + '\n'
    raise ValueError(signature)


def between(source, first, last):
    start = source.index(first)
    return source[start:source.index(last, start)]


death = read('cl_dll/death.cpp')
ammo = read('cl_dll/ammo.cpp')
events = read('cl_dll/ev_hldm.cpp')
view = read('cl_dll/view.cpp')
spectator = read('cl_dll/hud_spectator.cpp')
scores = read('cl_dll/vgui_ScorePanel.cpp')
viewport = read('cl_dll/vgui_TeamFortressViewport.cpp')
viewport_header = read('cl_dll/vgui_TeamFortressViewport.h')
hud = read('cl_dll/hud.h')
servers = read('cl_dll/hud_servers.cpp')
movement = read('pm_shared/pm_shared.c')

parts = {
    'sprites.inc': [body(hud, 'HSPRITE GetSprite('), body(hud, 'wrect_t& GetSpriteRect(')],
    'team_names.inc': [body(viewport_header, 'bool HasTeamName('), body(viewport_header, 'int GetValidClasses('),
                       body(viewport_header, 'const char *GetTeamName(')],
    'connect.inc': [body(read('cl_dll/vgui_ServerBrowser.cpp'), 'void DoConnect(')],
    'client.inc': [
        between(death, 'struct DeathNoticeItem', '#define DEATHNOTICE_TOP'),
        'DeathNoticeItem rgDeathNoticeList[MAX_DEATHNOTICES + 1];\n',
        body(death, 'CHudDeathNotice :: MsgFunc_DeathMsg('),
        body(ammo, 'CHudAmmo::MsgFunc_AmmoX('),
        body(ammo, 'CHudAmmo::MsgFunc_WeapPickup('),
        between(events, 'static int tracerCount', 'extern "C"'),
        body(view, 'static int V_LimitWaterDist('),
        body(view, 'void V_GetMapChasePosition('),
        body(view, 'int V_FindViewModelByWeaponModel('),
        body(spectator, 'void UTIL_StringToVector('),
        body(spectator, 'static char *ParseFileToken('),
        body(spectator, 'int UTIL_FindEntityInMap('),
        body(spectator, 'void CHudSpectator::FindPlayer('),
        body(scores, 'void ScorePanel::SortTeams('),
        body(scores, 'void ScorePanel::AddRow('),
        body(scores, 'void ScorePanel::SortPlayers('),
        body(scores, 'void ScorePanel::RebuildTeams('),
        body(viewport, 'int TeamFortressViewport::MsgFunc_TeamInfo('),
        body(viewport, 'int TeamFortressViewport::MsgFunc_TeamScore('),
        body(servers, 'int CHudServers::LoadMasterAddresses('),
        'void CTeamMenuPanel::Update() {\n' + between(read('cl_dll/vgui_teammenu.cpp'), '\t// Set the Map Title\n',
                                                      '\tm_pScrollPanel->validate();') + '}\n',
        body(movement, 'qboolean PM_AddToTouched('),
        body(movement, 'int PM_GetVisEntInfo('),
        body(movement, 'int PM_GetPhysEntInfo('),
    ],
}
output.mkdir(parents=True, exist_ok=True)
for name, bodies in parts.items():
    (output / name).write_bytes('\n'.join(bodies).encode('latin1'))
