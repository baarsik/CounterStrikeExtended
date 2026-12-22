"""Extract exact owned caller branches; dependencies are bound explicitly by the fixture."""
import argparse
import hashlib
import json
import re
from pathlib import Path
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--root', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()
args.output.mkdir(parents=True, exist_ok=True)
root = args.root
inputs = {}
def read(name):
    path = root / name
    raw = path.read_bytes()
    inputs[name] = hashlib.sha256(raw).hexdigest()
    return raw.decode('cp1252')
hud = read('src/cstrike/cl_dll/hud_vgui2print.cpp')
start = hud.index('\twchar_t format[2048];', hud.index('void CHudVGUI2Print::VGUI2HudPrintArgs('))
end = hud.index('\n}\n\nint CHudVGUI2Print::GetHudFontHeight', start)
(args.output / 'actual_hud.inc').write_text(hud[start:end] + '\n')
read('src/cstrike/cl_dll/message_format.h')
chat = read('src/cstrike/cl_dll/saytext.cpp')
start = chat.index('\twchar_t* format = wcsstr( localized, L"%s" );')
end = chat.index('\n\tg_sayTextLine[line].SetText(', start)
(args.output / 'actual_chat.inc').write_text(chat[start:end] + '\n')
# Wrapper extraction already records its complete production input and adaptation.
extractor = Path(__file__).resolve().parent.parent / 'wide_format/extract_wrappers.py'
subprocess.run([sys.executable, str(extractor), str(root), str(args.output / 'actual_wrappers.h')], check=True)
voice = read('src/cstrike/game_shared/voice_status_hud.cpp')
start = voice.index('void CVoiceLabel::RebuildLabelText()')
end = voice.index('\n#ifdef _MSC_VER', start)
(args.output / 'actual_voice.inc').write_text(voice[start:end] + '\n')
for name, variable, output in [('GameUI/labelslidercombo.cpp', 'text', 'actual_numeric64.inc'),
                               ('GameUI/CareerGameTasks.cpp', 'repeat', 'actual_numeric16.inc')]:
    text = read('src/' + name)
    call = re.search(r'swprintf\(\s*' + variable + r'\b', text).start()
    line = text.rfind('\n', 0, call) + 1
    previous = text.rfind('\n', 0, line - 1) + 1
    if text[previous:line].strip() == '#if defined(_WIN32)':
        # A platform split keeps both formatting branches.
        start = previous
        end = text.index('#endif', call) + len('#endif')
    else:
        # A single portable call is imported as its statement.
        start = line
        end = text.index(';', call) + 1
    (args.output / output).write_text(text[start:end] + '\n')
(args.output / 'inputs.json').write_text(json.dumps(inputs, indent=2) + '\n')
