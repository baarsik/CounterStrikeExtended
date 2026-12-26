#!/usr/bin/env python3
"""Exercise the chat formatter with hostile words and compare the format expander with printf for bundled strings."""
import importlib.util
from pathlib import Path
import re
import subprocess
import sys

root = Path(__file__).resolve().parents[3]
out = Path(sys.argv[1] if len(sys.argv) > 1 else root / 'build/live-localization') / 'cs-format-tests'
out.mkdir(parents=True, exist_ok=True)
spec = importlib.util.spec_from_file_location('extract', root / 'tests/native/network_platform/extract_functions.py')
extract = importlib.util.module_from_spec(spec)
spec.loader.exec_module(extract)

client = (root / 'src/cstrike/cl_dll/saytext.cpp').read_text(encoding='latin1')
table = (root / 'src/vgui2/src/LocalizedStringTable.cpp').read_text(encoding='latin1')
struct = client[client.index('struct ChatSource {'):client.index('std::wstring RenderChatSource(')]
(out / 'client_types.inc').write_text(struct)
(out / 'client.inc').write_text('\n\n'.join(extract.extract(client, name) for name in [
    'CHudSayText::FindAudMessage', 'CHudSayText::SayTextPrint', 'CHudSayText::MsgFunc_SayText']))
(out / 'table.inc').write_text(extract.extract(table, 'ConstructStringFromArgs'))


def unescape(text):
    return text.replace('\\"', '"').replace('\\n', '\n').replace('\\\\', '\\')


def literal(text, prefix=''):
    return prefix + '"' + ''.join('\\U%08x' % ord(c) if ord(c) >= 0xa0 else
                                  c if c.isalnum() or c in ' .,:;()-' else '\\%03o' % ord(c) for c in text) + '"'


localization = root / 'src/deploy/localization'
titles = set()
for path in sorted(localization.glob('cstrike*/titles.txt')):
    for line in path.read_text(encoding='utf-8').splitlines():
        if '%' in line:
            titles.add(line.strip())
assert 'Time Remaining:  %s:%.2s' in titles
resources = {}
for path in sorted(localization.glob('cstrike/resource/cstrike_*.txt')):
    for name, value in re.findall(r'^\s*"([^"\n]+)"\s+"((?:\\.|[^"\\])*)"', path.read_text(encoding='utf-8'), re.M):
        if '%' in value:
            resources.setdefault(name, set()).add(unescape(value))
assert len(resources) > 50
tokens = {name: sorted(values)[0] for name, values in resources.items()}
assert 'Cstrike_Name_Change' in tokens
translations = sorted(set().union(*resources.values()))
(out / 'strings.inc').write_text(
    'const char* const titles[]{\n' + ',\n'.join(literal(text) for text in sorted(titles)) + '};\n'
    'const std::map<std::string, std::wstring> tokens{\n' + ',\n'.join(
        '{%s, %s}' % (literal('#' + name), literal(text, 'L')) for name, text in sorted(tokens.items())) + '};\n'
    'const wchar_t* const translations[]{\n' + ',\n'.join(literal(text, 'L') for text in translations) + '};\n')

executable = out / 'format'
subprocess.run([
    'c++', '-std=c++17', '-g', '-O1', '-Wno-writable-strings', '-Wno-varargs', '-fsanitize=address,undefined',
    '-fno-sanitize-recover=undefined', '-fno-omit-frame-pointer',
    '-I', str(root / 'src/cstrike/cl_dll'), '-I', str(root / 'src/common'), '-I', str(out),
    str(root / 'tests/native/live_localization_cs/message_format_tests.cpp'),
    str(root / 'src/common/legacy_wide_format.cpp'), str(root / 'src/cstrike/common/parsemsg.cpp'),
    '-I', str(root / 'src/cstrike/common'), '-o', str(executable),
], check=True)
subprocess.run([str(executable)], check=True)
