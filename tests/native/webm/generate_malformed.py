"""Write small WebM files whose Vorbis headers are valid to the container but hostile to the decoder wrapper."""
from pathlib import Path
import struct
import sys

SAMPLE_RATE = 44100
PACKETS = 6
VIDEO_TRACK = 1
AUDIO_TRACK = 2


class Bits:
    """Vorbis packs fields from the least significant bit."""

    def __init__(self, *fields):
        self.value = 0
        self.count = 0
        for value, width in fields:
            self.value |= (value & ((1 << width) - 1)) << self.count
            self.count += width

    def data(self):
        return self.value.to_bytes((self.count + 7) // 8, 'little')


def identification(channels, block_bits):
    return (b'\x01vorbis' + struct.pack('<IBIiii', 0, channels, SAMPLE_RATE, 0, 0, 0)
            + bytes([block_bits | block_bits << 4, 1]))


COMMENT = b'\x03vorbis' + struct.pack('<I', 1) + b'x' + struct.pack('<I', 0) + b'\x01'

# One codebook, one floor, one residue, one mapping and one long-block mode: the smallest setup libvorbis accepts.
SETUP = b'\x05vorbis' + Bits(
    (0, 8), (0x564342, 24), (1, 16), (2, 24), (0, 1), (0, 1), (0, 5), (0, 5), (0, 4),
    (0, 6), (0, 16),
    (0, 6), (1, 16), (0, 5), (0, 2), (4, 4),
    (0, 6), (0, 16), (0, 24), (0, 24), (31, 24), (0, 6), (0, 8), (0, 3), (0, 1),
    (0, 6), (0, 16), (0, 1), (0, 1), (0, 2), (0, 8), (0, 8), (0, 8),
    (0, 6), (1, 1), (0, 16), (0, 16), (0, 8), (1, 1)).data()

SILENT_LONG_BLOCK = Bits((0, 1), (1, 1), (1, 1), (0, 13)).data()


def lacing(size):
    return b'\xff' * (size // 255) + bytes([size % 255])


def codec_private(first, first_size, second, second_size, third):
    return b'\x02' + lacing(first_size) + lacing(second_size) + first + second + third


def element(identifier, data):
    return bytes.fromhex(identifier) + (0x0100000000000000 | len(data)).to_bytes(8, 'big') + data


def unsigned(identifier, value):
    return element(identifier, value.to_bytes(4, 'big'))


def block(track, timecode, data):
    return element('A3', bytes([0x80 | track]) + struct.pack('>hB', timecode, 0x80) + data)


def webm(channels, private):
    header = element('1A45DFA3', unsigned('4286', 1) + unsigned('42F7', 1) + unsigned('42F2', 4)
                     + unsigned('42F3', 8) + element('4282', b'webm') + unsigned('4287', 2) + unsigned('4285', 2))
    info = element('1549A966', unsigned('2AD7B1', 1000000) + element('4489', struct.pack('>d', 100000.0))
                   + element('4D80', b'a') + element('5741', b'a'))
    video = element('AE', unsigned('D7', VIDEO_TRACK) + unsigned('73C5', VIDEO_TRACK) + unsigned('83', 1)
                    + element('86', b'V_VP8') + element('E0', unsigned('B0', 64) + unsigned('BA', 64)))
    audio = element('AE', unsigned('D7', AUDIO_TRACK) + unsigned('73C5', AUDIO_TRACK) + unsigned('83', 2)
                    + element('86', b'A_VORBIS') + element('63A2', private)
                    + element('E1', element('B5', struct.pack('>d', float(SAMPLE_RATE)))
                              + unsigned('9F', channels)))
    blocks = b''.join(block(AUDIO_TRACK, index, SILENT_LONG_BLOCK) + block(VIDEO_TRACK, index, bytes(8))
                      for index in range(PACKETS))
    return header + element('18538067', info + element('1654AE6B', video + audio)
                            + element('1F43B675', unsigned('E7', 0) + blocks))


output = Path(sys.argv[1])
output.mkdir(parents=True, exist_ok=True)
for channels in (1, 2, 6):
    for block_bits in (11, 12, 13):
        first = identification(channels, block_bits)
        private = codec_private(first, len(first), COMMENT, len(COMMENT), SETUP)
        (output / f'blocks-{channels}-{1 << block_bits}.webm').write_bytes(webm(channels, private))

first = identification(2, 11)
# A comment string of 60,000 bytes keeps libvorbis reading for as long as the declared header size allows.
comment = b'\x03vorbis' + struct.pack('<I', 60000) + b'x' * 8
OVERSIZED = 65025
for name, sizes in (('first', (OVERSIZED, len(COMMENT))), ('second', (len(first), OVERSIZED)),
                    ('total', (len(first), len(first) + len(comment) + 1))):
    private = codec_private(first, sizes[0], comment, sizes[1], b'')
    (output / f'headers-{name}.webm').write_bytes(webm(2, private))
