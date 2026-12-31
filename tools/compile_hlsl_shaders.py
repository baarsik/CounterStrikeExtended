"""Generate the embedded Direct3D 12 (DXBC) and Vulkan (SPIR-V) shaders from HLSL, or check that they are current.

The generated headers are committed, so a normal build only runs --check, which needs no shader compiler. A Windows
build fails when they are stale; a macOS build, which does not use them, only warns.
After changing a shader, a maintainer regenerates both formats on Windows and commits the result:

    python tools/compile_hlsl_shaders.py --format dxbc --compiler <Windows SDK>/bin/<version>/x64/fxc.exe
    python tools/compile_hlsl_shaders.py --format spirv --compiler <DirectX Shader Compiler>/bin/x64/dxc.exe

fxc comes with the Windows SDK. dxc must be a release built with SPIR-V support, which the SDK's copy is not.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SHADERS = Path(__file__).resolve().parent.parent / 'src' / 'engine' / 'render' / 'native' / 'shaders'
GENERATED = SHADERS / 'generated'
MANIFEST = 'manifest.json'

# One source file and one generated header per format for each family. gpu_shader_catalog.cpp lists the same entries.
FAMILIES = {
    'legacy_vertex': ['LegacyVertex', 'LegacyWorldVertex', 'LegacySingleTextureVertex',
                      'LegacyCompactSingleTextureVertex'],
    'legacy_fragment': ['LegacyFragmentHardwareSampling', 'LegacyFragmentAlphaTestHardwareSampling', 'LegacyFragment',
                        'LegacyFragmentAlphaTest', 'LegacyFragmentCoverage', 'LegacySingleTextureFragment',
                        'LegacySingleTextureFragmentAlphaTest', 'LegacySingleTextureFragmentCoverage',
                        'LegacyWaterFragment', 'LegacyFragmentHardwareSamplingFog',
                        'LegacyFragmentAlphaTestHardwareSamplingFog', 'LegacyFragmentFog',
                        'LegacyFragmentAlphaTestFog', 'LegacyFragmentCoverageFog', 'LegacySingleTextureFragmentFog',
                        'LegacySingleTextureFragmentAlphaTestFog', 'LegacySingleTextureFragmentCoverageFog',
                        'LegacyWaterFragmentFog', 'LegacySkyFragmentFog', 'LegacyFragmentHardwareSamplingSmooth',
                        'LegacyFragmentAlphaTestHardwareSamplingSmooth', 'LegacyFragmentCoverageSmooth',
                        'LegacySingleTextureFragmentSmooth', 'LegacySingleTextureFragmentAlphaTestSmooth',
                        'LegacySingleTextureFragmentCoverageSmooth', 'LegacyWaterFragmentSmooth'],
    'effect_vertex': ['RadarVertex'],
    'radar_primitive': ['RadarPrimitive'],
    'radar_mask': ['RadarMask'],
    'radar_map': ['RadarMesh', 'RadarTone'],
    'blur': ['RadarFilter', 'RadarBackdrop'],
    'night_vision': ['NightVisionBright', 'NightVisionAdapt', 'NightVisionComposite'],
    'glass': ['GlassVertex', 'GlassFragment'],
    'blit': ['BlitVertex', 'BlitFragment'],
    'soft_smoke': ['SmokeVertex', 'SmokeDepthRangeSamples', 'SmokeDepthRangeUsualSamples', 'SmokeDepthRangeSingle',
                   'SmokeDepthRangeReduce', 'SmokeVolume', 'SmokeCompositeSamples', 'SmokeCompositeUsualSamples',
                   'SmokeCompositeSingle', 'SmokeVolumeFog', 'SmokeCompositeSamplesFog',
                   'SmokeCompositeUsualSamplesFog', 'SmokeCompositeSingleFog'],
    'volumetric_fog': ['FogSkyVertex', 'FogSkyDepth', 'FogVertex', 'FogLight', 'FogBlocks', 'FogSum'],
    'ambient_occlusion': ['OcclusionVertex', 'OcclusionDepthSamples', 'OcclusionDepthSingle', 'OcclusionSearchHigh',
                          'OcclusionSearchLow', 'OcclusionFilter', 'OcclusionCompositeUsualSamples',
                          'OcclusionCompositeFirstSample', 'OcclusionCompositeSingle',
                          'OcclusionCompositeUsualSamplesFog', 'OcclusionCompositeFirstSampleFog',
                          'OcclusionCompositeSingleFog'],
    'bloom': ['BloomVertex', 'BloomLampVertex', 'BloomFindLampsSamples', 'BloomFindLampsSingle',
              'BloomShowLampsSamples', 'BloomShowLampsSingle', 'BloomReduce', 'BloomMix', 'BloomComposite'],
}

FORMATS = {
    'dxbc': {
        'symbol': 'kDxbc',
        'magic': b'DXBC',
        'profiles': {'vertex': 'vs_5_1', 'fragment': 'ps_5_1'},
        'flags': ['/nologo', '/WX', '/Ges', '/Gis', '/Zpc', '/O3'],
        'arguments': ('/T', '/E', '/Fo'),
        'version': ['/?'],
    },
    'spirv': {
        'symbol': 'kSpirv',
        'magic': b'\x03\x02\x23\x07',
        'profiles': {'vertex': 'vs_6_0', 'fragment': 'ps_6_0'},
        # Without fxc's /Gis counterpart: it makes dxc require SPV_KHR_float_controls, which SDL's Vulkan 1.0 device
        # does not enable. The HLSL marks the arithmetic that must not be fused as precise instead.
        'flags': ['-spirv', '-fspv-target-env=vulkan1.0', '-HV', '2018', '-Zpc', '-Ges', '-WX', '-O3'],
        'arguments': ('-T', '-E', '-Fo'),
        'version': ['--version'],
    },
}

BYTES_PER_LINE = 24


def stage(entry):
    return 'vertex' if entry.endswith('Vertex') else 'fragment'


def text_hash(path):
    """Hashes a text file the same way whether Git checked it out with LF or CRLF line endings."""
    return hashlib.sha256(path.read_bytes().replace(b'\r\n', b'\n')).hexdigest()


def source_hashes(family):
    """Hashes of the family's source and everything it includes, by path below the shader directory."""
    hashes = {}
    pending = [SHADERS / 'hlsl' / (family + '.hlsl')]
    while pending:
        path = pending.pop()
        name = path.resolve().relative_to(SHADERS).as_posix()
        if name in hashes:
            continue
        hashes[name] = text_hash(path)
        includes = re.findall(r'^\s*#\s*include\s+"([^"]+)"', path.read_text(encoding='utf-8'), re.MULTILINE)
        pending += [path.parent / include for include in includes]
    return dict(sorted(hashes.items()))


def header_name(name, family):
    return name + '_' + family + '.h'


def compile_entry(name, compiler, family, entry, directory):
    settings = FORMATS[name]
    profile = settings['profiles'][stage(entry)]
    output = Path(directory) / (entry + '.bin')
    target, entrypoint, destination = settings['arguments']
    command = [str(compiler), *settings['flags'], target, profile, entrypoint, entry, destination, str(output),
               str(SHADERS / 'hlsl' / (family + '.hlsl'))]
    result = subprocess.run(command, capture_output=True)
    if result.returncode or not output.is_file():
        raise RuntimeError(entry + ' failed:\n' + (result.stdout + result.stderr).decode(errors='replace'))
    data = output.read_bytes()
    if not data.startswith(settings['magic']):
        raise RuntimeError(entry + ' is not a ' + name + ' module')
    return data


def write_header(path, name, family, blobs):
    # Both drivers read the code as 32-bit words.
    lines = ['// Generated from shaders/hlsl/' + family + '.hlsl by tools/compile_hlsl_shaders.py. Do not edit.',
             '#pragma once', '', 'namespace cse {', 'namespace render {']
    for entry, data in blobs.items():
        lines += ['', 'alignas(4) static const unsigned char ' + FORMATS[name]['symbol'] + entry + '[] = {']
        lines += [','.join('0x%02x' % byte for byte in data[index:index + BYTES_PER_LINE]) + ','
                  for index in range(0, len(data), BYTES_PER_LINE)]
        lines += ['};']
    lines += ['', '}', '}', '']
    path.write_text('\n'.join(lines), encoding='utf-8', newline='\n')


def compiler_identity(name, compiler):
    result = subprocess.run([str(compiler), *FORMATS[name]['version']], capture_output=True)
    lines = [line.strip() for line in result.stdout.decode(errors='replace').splitlines() if line.strip()]
    return {'version': lines[0] if lines else 'unknown', 'sha256': hashlib.sha256(compiler.read_bytes()).hexdigest()}


def read_manifest(directory):
    path = directory / MANIFEST
    return json.loads(path.read_text(encoding='utf-8')) if path.is_file() else {}


def generate(name, compiler, directory):
    directory.mkdir(parents=True, exist_ok=True)
    families = {}
    with tempfile.TemporaryDirectory() as scratch, ThreadPoolExecutor(max_workers=4) as pool:
        sources = {family: source_hashes(family) for family in FAMILIES}
        jobs = {(family, entry): pool.submit(compile_entry, name, compiler, family, entry, scratch)
                for family, entries in FAMILIES.items() for entry in entries}
        failures = [str(job.exception()) for job in jobs.values() if job.exception()]
        if failures:
            raise SystemExit('\n'.join(failures))
        for family, entries in FAMILIES.items():
            blobs = {entry: jobs[family, entry].result() for entry in entries}
            header = directory / header_name(name, family)
            write_header(header, name, family, blobs)
            families[family] = {
                'sources': sources[family],
                'header': {'file': header.name, 'sha256': text_hash(header)},
                'entries': {entry: {'profile': FORMATS[name]['profiles'][stage(entry)], 'bytes': len(data),
                                    'sha256': hashlib.sha256(data).hexdigest()} for entry, data in blobs.items()},
            }
            for entry, data in blobs.items():
                print('%s %-42s %6d bytes' % (name, entry, len(data)))
    manifest = read_manifest(directory)
    manifest[name] = {'compiler': compiler_identity(name, compiler), 'flags': FORMATS[name]['flags'],
                      'families': families}
    text = json.dumps(manifest, indent=2, sort_keys=True) + '\n'
    (directory / MANIFEST).write_text(text, encoding='utf-8', newline='\n')


def problems(name, directory):
    """Reasons why a format's generated headers do not match the sources, the tool's settings or the manifest."""
    record = read_manifest(directory).get(name)
    if record is None:
        return [name + ': the manifest has no record of this format']
    found = []
    if record['flags'] != FORMATS[name]['flags']:
        found.append(name + ': the compiler flags changed')
    if set(record['families']) != set(FAMILIES):
        found.append(name + ': the shader families changed')
        return found
    for family, entries in FAMILIES.items():
        built = record['families'][family]
        if built['sources'] != source_hashes(family):
            found.append(name + ': the HLSL of ' + family + ' changed')
        profiles = {entry: FORMATS[name]['profiles'][stage(entry)] for entry in entries}
        if {entry: item['profile'] for entry, item in built['entries'].items()} != profiles:
            found.append(name + ': the entries of ' + family + ' changed')
        header = directory / header_name(name, family)
        if not header.is_file() or text_hash(header) != built['header']['sha256']:
            found.append(name + ': ' + header.name + ' is missing or was edited')
    return found


def check(names, directory, warn):
    """Reports stale headers and returns whether they are current. A warning does not end the build."""
    try:
        found = [problem for name in names for problem in problems(name, directory)]
    except (OSError, ValueError, KeyError) as error:
        found = ['the shaders or the manifest cannot be read: ' + repr(error)]
    if not found:
        return True
    message = ('Generated shaders are out of date:\n  ' + '\n  '.join(found) +
               '\nRegenerate them with tools/compile_hlsl_shaders.py on Windows.')
    if not warn:
        sys.exit(message)
    print('warning: ' + message + '\nThe Windows build fails until then. This build does not use them.',
          file=sys.stderr)
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='verify the generated headers without a compiler')
    parser.add_argument('--warn', action='store_true', help='with --check, report stale headers without failing')
    parser.add_argument('--stamp', type=Path,
                        help='with --check, a file that exists only while the headers are current')
    parser.add_argument('--format', choices=sorted(FORMATS), action='append',
                        help='format to generate, or to check (default for --check: all)')
    parser.add_argument('--compiler', type=Path, help='fxc.exe for dxbc, dxc.exe for spirv')
    parser.add_argument('--output-directory', type=Path, default=GENERATED,
                        help='where the headers and the manifest are (default: the source tree)')
    args = parser.parse_args()
    if args.check:
        # Without its stamp the check runs again in the next build, so a warning repeats until it is resolved.
        if args.stamp:
            args.stamp.unlink(missing_ok=True)
        if check(args.format or FORMATS, args.output_directory, args.warn) and args.stamp:
            args.stamp.parent.mkdir(parents=True, exist_ok=True)
            args.stamp.touch()
        return
    if args.warn or args.stamp:
        parser.error('--warn and --stamp need --check')
    if not args.format or len(args.format) != 1 or not args.compiler:
        parser.error('generating needs exactly one --format and its --compiler')
    if not args.compiler.is_file():
        parser.error(str(args.compiler) + ' does not exist')
    generate(args.format[0], args.compiler.resolve(), args.output_directory)


if __name__ == '__main__':
    main()
