"""Exact private method/data spans; no replacement owner class declarations."""
import argparse
import hashlib
import json
import re
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('--sdk', required=True, type=Path)
parser.add_argument('--output', required=True, type=Path)
args = parser.parse_args()
args.output.mkdir(exist_ok=True)


def body(text, pattern):
    match = re.search(pattern, text, re.M)
    assert match, pattern
    first = text.index('{', match.end())
    depth = 1
    end = first + 1
    while depth:
        if text[end] == '{':
            depth += 1
        elif text[end] == '}':
            depth -= 1
        end += 1
    return text[match.start():end]


hw = (args.sdk / 'engine/vgui_EngineSurfaceHW.cpp').read_text(encoding='cp1252')
start = hw.index('struct Texture\n')
end = hw.index('struct VertexBuffer_t', start)
parts = [hw[start:end], 'int g_iVertexBufferEntriesUsed;']
for name in ['VguiSurfaceTexturesLessFunc', 'staticGetTextureById', 'staticAllocTextureForId']:
    # Explicitly require the definition line (declaration may precede it).
    parts.append(body(hw, r'^static [^;\n]*\b' + name + r'\([^;\n]*\)\n(?=\{)'))
(args.output / 'hw_metadata.inc').write_text('\n\n'.join(parts) + '\n')
shared_retirement = (body(hw, r'^static bool RetireSurfaceTexture\([^\n]*\) noexcept')
                     if 'static bool RetireSurfaceTexture(' in hw else '')
parts = []
for name in ['UploadEngineFontPage', 'RetireEngineFontPage']:
    parts.append(body(hw, r'^bool ' + name + r'\([^\n]*\) noexcept'))
(args.output / 'hw_retirement.inc').write_text(shared_retirement + '\nnamespace cse_vgui1_native {\n' + '\n\n'.join(parts) + '\n}\n')

runtime = (args.sdk / 'engine/VGui1NativeRuntime.cpp').read_text()
(args.output / 'upload_fence.inc').write_text('namespace cse_vgui1_native {\n'
    + body(runtime, r'^bool UploadOwnedInterface\([^\n]*\n[^\n]*\) noexcept') + '\n}\n')

inputs = [args.sdk / 'engine' / name for name in ['vgui_EngineSurfaceHW.cpp',
                                                               'vgui_EngineSurface.h', 'VGui1NativeRuntime.cpp']]
outputs = sorted(args.output.glob('*.inc'))
(args.output / 'extraction-identities.json').write_text(json.dumps({
    'inputs': {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in inputs},
    'outputs': {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in outputs}
}, indent=2) + '\n')
