#!/usr/bin/env python3
"""Validate the vendored SDL3 header payload."""
from pathlib import Path
import argparse
import hashlib

ROOT = Path(__file__).resolve().parents[1]
VERSION = '3.4.20'
MANIFEST_SHA256 = '927f50872c176581e4ac4142e960b41aa19fe4d4254d62b2d9ca2928c0fd2dd9'


def payload_hashes(root):
    manifest = root / 'SHA256SUMS'
    if not manifest.is_file():
        raise ValueError('Missing SDL3 payload manifest: ' + str(manifest))
    if hashlib.sha256(manifest.read_bytes()).hexdigest() != MANIFEST_SHA256:
        raise ValueError('SDL3 payload manifest hash mismatch')
    entries = {}
    for line in manifest.read_text().splitlines():
        digest, relative = line.split('|')
        if (len(digest) != 64 or any(c not in '0123456789abcdef' for c in digest)
                or Path(relative).is_absolute() or '..' in Path(relative).parts or relative in entries):
            raise ValueError('Invalid SDL3 payload manifest entry: ' + line)
        entries[relative] = digest
    required = {'include/SDL3/SDL.h', 'include/SDL3/SDL_version.h', 'LICENSE.txt', 'README.md', 'INSTALL.md'}
    if not required.issubset(entries):
        raise ValueError('Incomplete SDL3 payload manifest')
    return entries


def validate_payload(root):
    entries = payload_hashes(root)
    for relative, expected in entries.items():
        path = root / relative
        if not path.is_file():
            raise ValueError('Missing SDL3 payload: ' + str(path))
        if hashlib.sha256(path.read_bytes()).hexdigest() != expected:
            raise ValueError('SDL3 hash mismatch: ' + str(path))
    return entries


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT / 'src/external/SDL3')
    args = parser.parse_args()
    try:
        entries = validate_payload(args.root)
    except (ValueError, OSError) as error:
        parser.exit(1, str(error) + '\n')
    print(f'Validated SDL3 {VERSION} headers: {len(entries)} files.')


if __name__ == '__main__':
    main()
