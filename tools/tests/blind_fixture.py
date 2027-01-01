"""Made-up tests, clips and recordings for the tests of botbrain_blind. No game, no video and no real recording."""
import contextlib
import json
import os
import socket
import struct
import threading

from botbrain_blind import server

CLIP_BYTES = 5000


def box(kind, body):
    return struct.pack('>I4s', len(body) + 8, kind) + body


def movie(seconds=20, frames=1200, extra=0, date=0, telling=b''):
    """An mp4 of one track as far as the tool reads it: no picture in it plays."""
    head = struct.pack('>IIIII', 0, date, 0, 600, seconds * 600)
    track = struct.pack('>III', 0, date, 0) + bytes(64) + struct.pack('>II', 1280 << 16, 720 << 16)
    sizes = struct.pack('>III', 0, 0, frames)
    kinds = struct.pack('>IIII', 0, 1, 0, 0)[:12] + b'avc1'
    table = box(b'stbl', box(b'stsz', sizes) + box(b'stsd', kinds))
    media = box(b'mdia', box(b'mdhd', head) + box(b'minf', table))
    index = box(b'moov', box(b'mvhd', head) + box(b'trak', box(b'tkhd', track) + media) + telling)
    return box(b'ftyp', b'isom') + index + box(b'mdat', os.urandom(CLIP_BYTES + extra))


def write_clips(folder, ids):
    """A clip for each id, each of another size, as an encoder makes them."""
    folder.clips.mkdir(exist_ok=True)
    for number, name in enumerate(sorted(ids)):
        (folder.clips / f'{name}.mp4').write_bytes(movie(extra=97 * number))


def answer(pair, choice, **more):
    """What the page sends for a pair of pairs.json."""
    return {'pair': pair['pair'], 'a': pair['a'], 'b': pair['b'], 'rev': 1, 'choice': choice, 'chosen_at': 1000,
            'at': 1000, 'first_played': 'A', 'choice_seconds': 50, 'seconds': 110, **more}


@contextlib.contextmanager
def served(root, session='first', answers=None):
    """A running page on a free port, as a Page to talk to."""
    test = server.open_test(root, session, answers or root / 'answers')
    with server.Server(test, 0) as running:
        thread = threading.Thread(target=running.serve_forever, daemon=True)
        thread.start()
        try:
            yield Page(running)
        finally:
            running.shutdown()
            thread.join()


class Page:
    """Asks the server byte by byte, so that nothing tidies up a path or a header on the way."""

    def __init__(self, running):
        self.server = running
        self.port = running.server_address[1]

    def ask(self, path, method='GET', body=b'', **headers):
        lines = {'Host': f'127.0.0.1:{self.port}', 'Connection': 'close'}
        lines.update({name.replace('_', '-'): value for name, value in headers.items()})
        if body:
            lines.setdefault('Content-Length', str(len(body)))
        text = f'{method} {path} HTTP/1.1\r\n' + ''.join(f'{name}: {value}\r\n' for name, value in lines.items())
        with socket.create_connection(('127.0.0.1', self.port), timeout=5) as connection:
            connection.sendall(text.encode() + b'\r\n' + body)
            data = b''
            while part := connection.recv(1 << 16):
                data += part
        head, _, rest = data.partition(b'\r\n\r\n')
        rows = head.decode().split('\r\n')
        return int(rows[0].split()[1]), dict(row.split(': ', 1) for row in rows[1:]), rest

    def post(self, body, **headers):
        headers.setdefault('Content_Type', 'application/json')
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        return self.ask('/api/save', 'POST', data, **headers)[0]

    def state(self):
        return json.loads(self.ask('/api/state')[2])
