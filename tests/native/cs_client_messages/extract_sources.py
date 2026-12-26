"""Collect the production function bodies that message_tests.cpp compiles."""
from pathlib import Path
import sys


def block(source, signature):
    """Return a function that starts in the first column; braces in its text do not matter."""
    start = source.index(signature)
    return source[start:source.index('\n}', start) + 2]


def member(source, signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


def optional(source, signature):
    return [block(source, signature)] if signature in source else []


root = Path(sys.argv[1]).resolve() / 'src/cstrike'
output = Path(sys.argv[2])


def read(path):
    return (root / path).read_text(encoding='latin1').replace('\r\n', '\n')


header = read('cl_dll/hud.h')
messages = read('cl_dll/hud_msg.cpp')
ammo = read('cl_dll/ammo.cpp')
spectator = read('cl_dll/hud_spectator.cpp')
events = read('cl_dll/ev_hldm.cpp')
chat = read('cl_dll/saytext.cpp')
menu = read('vgui2/game_controls/CreateCommandMenu.cpp')
rectangles = [member(header, 'wrect_t& GetSpriteRect(')]
rectangles += [member(header, f'int GetSprite{side}(') for side in ('Width', 'Height')]
tracer_counter = optional(events, 'static int* TracerCounter(')
if tracer_counter:
    tracer_counter.append('#define CSE_TRACER_COUNTER 1')
bodies = [
    '#define SPRITE_RECT_MEMBERS ' + ' \\\n'.join(
        line for text in rectangles for line in text.splitlines() if not line.strip().startswith('//')),
    *optional(messages, 'static void AppendCommandWord('),
    *(block(messages, f'void CHud::{name}(') for name in
      ('MsgFunc_HostagePos', 'MsgFunc_HostageK', 'SendAutoBuyString', 'SendRebuyString')),
    block(read('cl_dll/hud.cpp'), 'int CHud::MsgFunc_HLTV('),
    block(read('cl_dll/health.cpp'), 'int CHudHealth::MsgFunc_ClCorpse('),
    *(block(ammo, f'int CHudAmmo::{name}(') for name in ('MsgFunc_AmmoX', 'MsgFunc_WeapPickup')),
    block(ammo, 'void WeaponsResource :: LoadWeaponSprites('),
    block(spectator, 'int UTIL_FindEntityInMap('),
    block(spectator, 'void CHudSpectator::FindPlayer('),
    *(line for line in events.splitlines() if line.startswith(('constexpr int MAX_TRACER_CLIENTS',
                                                              'static int tracerCount'))),
    *tracer_counter,
    block(read('cl_dll/hud_vgui2print.cpp'), 'int CHudVGUI2Print::DrawVGUI2String( wchar_t* text'),
    block(read('cl_dll/VGUI/counterstrikeviewport.cpp'), 'int CounterStrikeViewport::MsgFunc_TeamScore('),
    *(line for line in chat.splitlines() if line.startswith(('#define MAX_LINES', '#define MAX_CHARS_PER_LINE',
                                                            '#define LINE_START', '#define MAX_LINE_WIDTH'))),
    'SayTextLine g_sayTextLine[MAX_LINES + 1];',
    block(chat, 'void CHudSayText::EnsureTextFitsInOneLineAndWrapIfHaveTo('),
    block(menu, 'Menu* CCreateCommandComboMenu::CreateCommandMenu('),
]
output.write_text('\n\n'.join(bodies) + '\n', encoding='latin1')
