"""Copy the client library's part of night vision, from its helpers to the drawing, without changing it."""
from pathlib import Path
import sys

source, output = sys.argv[1:]
text = Path(source).read_bytes().decode('cp1252').replace('\r\n', '\n')
helpers = text[text.index('\nnamespace {'):text.index('CHudNightVision::~CHudNightVision()')]
parts = [helpers]
for name in ('Reset', 'MsgFunc_NVGToggle', 'Draw'):
    start = text.index(f' CHudNightVision::{name}(')
    start = text.rindex('\n', 0, start) + 1
    parts.append(text[start:text.index('\n}\n', start) + len('\n}\n')])
Path(output).write_text('\n'.join(parts), encoding='utf-8')
