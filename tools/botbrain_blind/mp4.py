"""What a clip's file is made of, and how files are made to tell nothing by their size."""
import hashlib
import os
import struct
from pathlib import Path

CHUNK = 1 << 20
CONTAINERS = ('moov', 'trak', 'mdia', 'minf', 'stbl', 'edts', 'udta')
DATED = ('mvhd', 'tkhd', 'mdhd')
# Boxes in which a program could write names, dates or how the file was made.
TELLING = {'udta', 'meta', 'ilst', 'uuid'}
FILLER = b'free'
BOX_HEAD = 8
# Files grow to a multiple of this, so that one filmed anew later mostly fits without touching the others.
STEP = 1 << 20


def boxes(data, start, end):
    """(kind, start of the body, end) of each box of an mp4."""
    while start + BOX_HEAD <= end:
        size, kind = struct.unpack_from('>I4s', data, start)
        body = start + BOX_HEAD
        if size == 1:
            size = struct.unpack_from('>Q', data, body)[0]
            body += 8
        elif size == 0:
            size = end - start
        if size < BOX_HEAD:
            return
        yield kind.decode('latin-1'), body, min(start + size, end)
        start += size


def every(data, start, end, inside=()):
    for kind, body, stop in boxes(data, start, end):
        yield (*inside, kind), body, stop
        if kind in CONTAINERS:
            yield from every(data, body, stop, (*inside, kind))


def describe(path):
    """Size, length, frames and codec of a clip, whether its index comes first, and what could tell where it is from."""
    data = Path(path).read_bytes()
    order = [kind for kind, _, _ in boxes(data, 0, len(data))]
    about = {'index first': 'moov' in order and 'mdat' in order and order.index('moov') < order.index('mdat'),
             'tracks': 0, 'size': None, 'seconds': None, 'frames': None, 'codec': None,
             'dated': False, 'strange': False}
    for kinds, body, end in every(data, 0, len(data)):
        kind = kinds[-1]
        wide = kind in DATED and data[body] == 1
        about['tracks'] += kind == 'trak'
        about['strange'] |= kind in TELLING
        if kind in DATED:
            about['dated'] |= any(data[body + 4:body + (20 if wide else 12)])
        if kind == 'tkhd':
            about['size'] = tuple(side >> 16 for side in struct.unpack_from('>II', data, end - 8))
        elif kind == 'mdhd':
            scale, length = struct.unpack_from('>IQ' if wide else '>II', data, body + (20 if wide else 12))
            about['seconds'] = round(length / scale, 2)
        elif kind == 'stsz':
            about['frames'] = struct.unpack_from('>I', data, body + 8)[0]
        elif kind == 'stsd':
            about['codec'] = data[body + 12:body + 16].decode('latin-1')
    return about


def without_filler(path):
    """The size of a file without the empty box at its end."""
    size = path.stat().st_size
    with open(path, 'rb') as file:
        at = 0
        while at + BOX_HEAD <= size:
            file.seek(at)
            length, kind = struct.unpack('>I4s', file.read(BOX_HEAD))
            if length == 1:
                length = struct.unpack('>Q', file.read(8))[0]
            if length < BOX_HEAD:
                break
            if kind == FILLER and at + length == size:
                return at
            at += length
    return size


def checksum(path):
    """Of what the encoder wrote, whatever empty box has been put behind it."""
    left, made = without_filler(path), hashlib.sha256()
    with open(path, 'rb') as file:
        while left > 0 and (data := file.read(min(CHUNK, left))):
            made.update(data)
            left -= len(data)
    return made.hexdigest()


def make_equal(paths):
    """Gives all files one size by an empty box at the end, which players skip, and takes their dates away."""
    paths = [Path(path) for path in paths]
    sizes = {path: without_filler(path) for path in paths}
    size = -(-(max(sizes.values()) + BOX_HEAD) // STEP) * STEP
    for path, own in sizes.items():
        if path.stat().st_size != size:
            with open(path, 'r+b') as file:
                file.truncate(own)
                file.seek(own)
                file.write(struct.pack('>I4s', size - own, FILLER))
                file.truncate(size)
        os.utime(path, (0, 0))
