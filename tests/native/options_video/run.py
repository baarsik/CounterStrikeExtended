"""Runs the Video page tests once for each language of the game."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[3]

parser = argparse.ArgumentParser()
parser.add_argument('--packet', type=Path, required=True, help='Output of build_vgui_component.py')
parser.add_argument('--vgui', type=Path, required=True)
parser.add_argument('--filesystem', type=Path, required=True)
parser.add_argument('--output', type=Path, required=True)
args = parser.parse_args()

manifest = json.loads((ROOT / 'src/deploy/localization/manifest.json').read_text(encoding='utf-8'))
platform = ROOT / 'tests/native/live_localization_vgui/platform'
failed = []
for language in manifest['languages']:
    command = [args.packet / 'vgui_tests', args.vgui, args.filesystem, args.packet / 'resources',
               args.output / language, language, platform]
    if subprocess.run([str(value) for value in command]).returncode != 0:
        failed.append(language)
if failed:
    sys.exit('Failed languages: ' + ', '.join(failed))
