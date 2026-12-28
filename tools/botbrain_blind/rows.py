"""Reads what hltvrows (reader/) wrote of a recording, and the protocol of a recording. The same for every source."""
import struct
from pathlib import Path

import numpy as np

# As Row and Mark in reader/hltvrows.cpp.
ROW = np.dtype([('server', '<f4'), ('demo', '<f4'), ('message', '<i4'), ('entity', 'u1'), ('team', 'u1'),
                ('alive', 'u1'), ('duck', 'u1'), ('ladder', 'u1'), ('shots', 'u1'), ('spectator', 'u1'),
                ('weapon', 'u1'), ('x', '<f4'), ('y', '<f4'), ('z', '<f4'), ('pitch', '<f4'), ('yaw', '<f4'),
                ('sequence', '<i2'), ('gait', '<i2'), ('model', '<i2'), ('effects', '<i2'), ('frame', '<f4'),
                ('person', '<u4'), ('reached', 'u1'), ('inView', 'u1'), ('enemy', 'u1'), ('mateAlive', 'u1'),
                ('enemyYaw', '<f4'), ('enemyPitch', '<f4'), ('enemyDistance', '<f4'), ('hidden', '<f4'),
                ('mate', '<f4')])
MARK = np.dtype([('server', '<f4'), ('demo', '<f4'), ('kind', '<i4'), ('value', '<i4')])
MAGIC = 0x574f5248
HEAD_BYTES = 16
ROUND_TIME, PLANTED, ROUND_END = 1, 2, 3

# The only network protocol the client plays; it leaves recordings of older ones at once.
PROTOCOL = 48
OLDEST_PROTOCOL = 40
DEMO_HEADER_BYTES = 544
MAP_AT, MAP_BYTES = 16, 260
# How much of a recording is searched for the server's first message.
SEARCHED_BYTES = 2_000_000
SVC_SERVERINFO = 11
# From the message's number to the game's folder: the number, 3 whole numbers, 16 bytes of checksum and 3 bytes.
BEFORE_FOLDER = 32


def read(path):
    """Rows of players, and marks: ROUND_TIME with the seconds shown, PLANTED with 1 or 0, ROUND_END."""
    data = Path(path).read_bytes()
    if len(data) < HEAD_BYTES:
        raise ValueError(f'{path}: not a file of rows')
    magic, rows, marks, size = (int(value) for value in np.frombuffer(data, '<u4', 4))
    if magic != MAGIC or size != ROW.itemsize or len(data) != HEAD_BYTES + rows * size + marks * MARK.itemsize:
        raise ValueError(f'{path}: not a file of rows')
    return np.frombuffer(data, ROW, rows, HEAD_BYTES), np.frombuffer(data, MARK, marks, HEAD_BYTES + rows * size)


def write(path, rows, marks):
    """The same file, for made-up recordings."""
    head = np.array([MAGIC, len(rows), len(marks), ROW.itemsize], '<u4')
    Path(path).write_bytes(head.tobytes() + rows.tobytes() + marks.tobytes())


def map_of(path):
    """The map that a recording's header names, in small letters as servers differ in that, or None."""
    with open(path, 'rb') as file:
        head = file.read(DEMO_HEADER_BYTES)
    if not head.startswith(b'HLDEMO') or len(head) < DEMO_HEADER_BYTES:
        return None
    return head[MAP_AT:MAP_AT + MAP_BYTES].split(b'\0')[0].decode('latin-1').lower()


def protocol_of(path):
    """The protocol that the server's first message in a recording names, or None. Some recordings say 48 in their
    header and 47 inside, and the client goes by the inside."""
    with open(path, 'rb') as file:
        head = file.read(SEARCHED_BYTES)
    if not head.startswith(b'HLDEMO'):
        return None
    at = DEMO_HEADER_BYTES
    while (at := head.find(b'cstrike\0', at + 1)) > 0:
        begin = at - BEFORE_FOLDER
        if begin >= 0 and head[begin] == SVC_SERVERINFO:
            number = struct.unpack_from('<i', head, begin + 1)[0]
            if OLDEST_PROTOCOL <= number <= PROTOCOL:
                return number
    return None


def update_seconds(rows):
    """The middle time between two updates of a recording."""
    if not len(rows):
        return None
    first = np.unique(rows['message'], return_index=True)[1]
    steps = np.diff(rows['server'][first].astype(float))
    return float(np.median(steps)) if len(steps) else None
