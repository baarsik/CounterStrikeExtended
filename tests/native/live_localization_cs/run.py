#!/usr/bin/env python3
import argparse
from pathlib import Path
import subprocess
root=Path(__file__).resolve().parents[3]
parser=argparse.ArgumentParser()
parser.add_argument('--evidence',type=Path,default=root/'build/live-localization',help='folder for generated sources and programs')
evidence=parser.parse_args().evidence.resolve()
out=evidence/'cs-tests'
out.mkdir(parents=True,exist_ok=True)
subprocess.run(['c++','-std=c++17','-Wall','-Wextra','-Werror','-Wno-self-assign-overloaded','-Wno-self-move',
                '-fsanitize=address,undefined','-I',str(root/'src/public'),
                str(root/'tests/native/live_localization_cs/snapshot_tests.cpp'),'-o',str(out/'snapshot')],check=True)
subprocess.run([str(out/'snapshot')],check=True)
for suite in ['owner_tests.py','text_tests.py','console_tests.py','hud_tests.py','local_hint_tests.py','center_tests.py','chat_tests.py','message_format_tests.py','menu_tree_tests.py','viewport_tests.py','spectator_tests.py']:
    subprocess.run(['python3',str(root/'tests/native/live_localization_cs'/suite),str(evidence)],check=True)
print('CS live-localization: snapshot and eleven production-owner suites passed (ASan/UBSan).')
