"""The page of a test: one local server for the page, the listed clips and the answers. Needs nothing beside Python.

It listens on 127.0.0.1 only and serves three fixed files of page/, the order of the pairs (numbers, clip ids and where
a block ends, nothing else that pairs.json may hold) and clips/<id>.mp4 for ids that stand in pairs.json. All else is
404. It never opens anything in sealed/.

Answers go to answers/<session>.jsonl, one JSON object a line, only ever appended. A pair can have many lines ("draft"
before a choice, "answer" from then on); rank() says which one counts.
"""
import datetime
import errno
import hashlib
import json
import os
import random
import re
import stat
import struct
import sys
import threading
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from botbrain_blind import mp4
from botbrain_blind.settings import SettingsError

HERE = Path(__file__).resolve().parent / 'page'
ID = re.compile(r'[A-Za-z0-9_-]{1,64}')
CHOICES = ('A2', 'A1', '0', 'B1', 'B2', 'skip')
REASONS = ('aim', 'looking', 'movement', 'fighting', 'decisions')
PAGE = {
    '/': ('index.html', 'text/html; charset=utf-8'),
    '/app.js': ('app.js', 'text/javascript; charset=utf-8'),
    '/style.css': ('style.css', 'text/css; charset=utf-8'),
}
POLICY = ("default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; media-src 'self' blob:; "
          "img-src 'self' data:; base-uri 'none'; form-action 'none'")
MAX_BODY = 256 * 1024
MAX_EVENTS = 600
MAX_MARKS = 200
MAX_NOTE = 4000
CHUNK = 256 * 1024
LATEST = 1e14               # above any time of day in milliseconds
TRIAL = 'trial'


def read_pairs(path):
    """([(number, id a, id b)] in the order shown, [after how many pairs a block ends]). A plain list of pairs, as the
    first test had, will do too. Anything else in the file is left behind here."""
    data = json.loads(Path(path).read_text(encoding='utf-8'))
    rows, stops = (data.get('pairs'), data.get('stops', [])) if isinstance(data, dict) else (data, [])
    if not isinstance(rows, list) or not rows:
        raise ValueError('no pairs')
    pairs = []
    for index, row in enumerate(rows, 1):
        if not isinstance(row, dict):
            raise ValueError(f'entry {index}: not an object')
        number, a, b = row.get('pair'), row.get('a'), row.get('b')
        if isinstance(number, bool) or not isinstance(number, int):
            raise ValueError(f'entry {index}: the pair number is not a whole number')
        for clip in (a, b):
            if not isinstance(clip, str) or not ID.fullmatch(clip):
                raise ValueError(f'entry {index}: a clip id is missing or has other signs than A-Z a-z 0-9 _ -')
        if a == b:
            raise ValueError(f'entry {index}: the same clip on both sides')
        pairs.append((number, a, b))
    if len({number for number, _, _ in pairs}) != len(pairs):
        raise ValueError('a pair number stands twice')
    if not isinstance(stops, list) or any(isinstance(stop, bool) or not isinstance(stop, int) for stop in stops):
        raise ValueError('stops: not a list of whole numbers')
    return pairs, sorted({stop for stop in stops if 0 < stop <= len(pairs)})


def first_sides(pairs):
    """Which clip "one after the other" begins with: A and B equally often in every four pairs, and nothing to do
    with what the clips are. Without it "played first" and "side A" would be the same thing."""
    seed = hashlib.sha256(json.dumps(pairs).encode()).hexdigest()
    draw = random.Random(seed)
    sides = []
    while len(sides) < len(pairs):
        block = ['A', 'A', 'B', 'B']
        draw.shuffle(block)
        sides += block
    return sides[:len(pairs)]


def number(value, low=0.0, high=1e9):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not low <= value <= high:
        return None
    return round(float(value), 3)


def one_of(value, options):
    return value if value in options else None


def clean(body, pairs):
    """The known fields of a saved pair, with known kinds of values. Raises ValueError for what cannot be used."""
    if not isinstance(body, dict):
        raise ValueError('not an object')
    pair = body.get('pair')
    if (pair, body.get('a'), body.get('b')) not in pairs:
        raise ValueError('no such pair')
    choice = body.get('choice')
    if choice is not None and choice not in CHOICES:
        raise ValueError('no such choice')
    rev = body.get('rev')
    if isinstance(rev, bool) or not isinstance(rev, int) or rev < 0:
        raise ValueError('no revision')
    out = {'type': 'draft' if choice is None else 'answer', 'pair': pair, 'a': body['a'], 'b': body['b'], 'rev': rev,
           'choice': choice, 'reasons': clean_reasons(body.get('reasons')), 'marks': clean_marks(body.get('marks'))}
    note = body.get('note')
    out['note'] = note[:MAX_NOTE] if isinstance(note, str) else ''
    out['first_played'] = one_of(body.get('first_played'), ('A', 'B', 'both'))
    out['first_offered'] = one_of(body.get('first_offered'), ('A', 'B'))
    for name in ('seconds', 'choice_seconds', 'visits'):
        out[name] = number(body.get(name))
    for name in ('at', 'chosen_at'):
        out[name] = number(body.get(name), high=LATEST)
    for name in ('starts', 'watched', 'half_speed', 'large', 'frames', 'dropped'):
        row = body.get(name)
        out[name] = {side: number(row.get(side)) or 0 for side in 'AB'} if isinstance(row, dict) else {'A': 0, 'B': 0}
    events = body.get('events')
    out['events'] = [[part[:16] if isinstance(part, str) else number(part) for part in event]
                     for event in (events if isinstance(events, list) else [])[-MAX_EVENTS:]
                     if isinstance(event, list) and 2 <= len(event) <= 5]
    return out


def clean_reasons(given):
    reasons = {}
    for name in REASONS:
        row = given.get(name) if isinstance(given, dict) else None
        if isinstance(row, dict) and (kept := {side: row[side] for side in 'AB' if row.get(side) in ('good', 'bad')}):
            reasons[name] = kept
    return reasons


def clean_marks(given):
    marks = []
    for mark in (given if isinstance(given, list) else [])[:MAX_MARKS]:
        at = number(mark.get('t'), high=3600) if isinstance(mark, dict) else None
        if at is not None:
            marks.append({'clip': one_of(mark.get('clip'), ('A', 'B')), 't': at,
                          'verdict': one_of(mark.get('verdict'), ('good', 'bad')),
                          'together': mark.get('together') is True, 'rate': number(mark.get('rate'))})
    return marks


def rank(row):
    """The line of a pair with the highest rank counts. A choice is never withdrawn, so a line without one never
    replaces one with it; the later choice counts, and of the lines with the same choice the one saved last. "rev"
    alone would not do: every tab of the browser counts its own."""
    return row['choice'] is not None, row.get('chosen_at') or 0, row.get('at') or 0, row['rev']


def read_answers(path, pairs):
    """{pair number: the line that counts} of every pair that is still in the test."""
    newest = {}
    if not Path(path).exists():
        return newest
    with open(path, encoding='utf-8') as file:
        for line in file:
            try:
                row = json.loads(line)
                key = row['pair'], row['a'], row['b']
                if key in pairs and (key[0] not in newest or rank(row) >= rank(newest[key[0]])):
                    newest[key[0]] = row
            except (ValueError, KeyError, TypeError, AttributeError):
                continue  # a line cut short when the computer went down
    return newest


class Test:
    def __init__(self, root, session, answers):
        root = Path(root)
        self.pairs, self.stops = read_pairs(root / 'pairs.json')
        self.known = set(self.pairs)
        self.clips = root / 'clips'
        self.ids = {clip for _, a, b in self.pairs for clip in (a, b)}
        self.first = first_sides(self.pairs)
        self.session = session
        self.path = Path(answers) / f'{session}.jsonl'
        about = json.dumps([self.pairs, os.path.realpath(self.path)])
        self.mark = hashlib.sha256(about.encode()).hexdigest()[:16]
        self.lock = threading.Lock()
        self.answers = read_answers(self.path, self.known)

    def state(self):
        with self.lock:
            return {'pairs': [{'pair': pair, 'a': a, 'b': b, 'first': side}
                              for (pair, a, b), side in zip(self.pairs, self.first)],
                    'stops': self.stops, 'saved': {str(pair): row for pair, row in self.answers.items()}}

    def save(self, body):
        row = clean(body, self.known)
        row['saved'] = datetime.datetime.now().astimezone().isoformat(timespec='milliseconds')
        line = json.dumps(row, separators=(',', ':')) + '\n'
        with self.lock:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            with open(self.path, 'ab+') as file:
                # After a line that was cut short this one shall stand on its own.
                if file.tell():
                    file.seek(-1, os.SEEK_END)
                    if file.read(1) != b'\n':
                        file.write(b'\n')
                file.write(line.encode())
                file.flush()
                os.fsync(file.fileno())
            before = self.answers.get(row['pair'])
            if before is None or rank(row) >= rank(before):
                self.answers[row['pair']] = row

    def open_clip(self, clip):
        """A listed clip that is a plain file of the clips folder, never what a link points to."""
        if clip not in self.ids:
            return None
        path = self.clips / f'{clip}.mp4'
        try:
            if path.is_symlink():
                return None
            handle = os.open(path, os.O_RDONLY | getattr(os, 'O_NOFOLLOW', 0) | getattr(os, 'O_BINARY', 0))
        except OSError:
            return None
        if not stat.S_ISREG(os.fstat(handle).st_mode):
            os.close(handle)
            return None
        return os.fdopen(handle, 'rb')


def parse_range(text, size):
    """(first, last) of a "Range" header, None for the whole file, or False if it cannot be served."""
    match = re.fullmatch(r'bytes=(\d*)-(\d*)', text.strip()) if text else None
    if not match or match.groups() == ('', ''):
        return None
    first, last = match.groups()
    if first == '':
        length = min(int(last), size)
        return (size - length, size - 1) if length else False
    first = int(first)
    last = min(int(last), size - 1) if last else size - 1
    if first >= size:
        return False
    return (first, last) if first <= last else None


class Handler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    server_version = 'clips'
    sys_version = ''
    timeout = 60

    def log_message(self, *_):
        pass

    def head(self, status, kind, length, extra=()):
        self.send_response(status)
        for name, value in (('Content-Type', kind), ('Content-Length', str(length)), ('Cache-Control', 'no-store'),
                            ('X-Content-Type-Options', 'nosniff'), ('Referrer-Policy', 'no-referrer'),
                            ('Content-Security-Policy', POLICY), *extra):
            self.send_header(name, value)
        self.end_headers()

    def reply(self, status, kind, data, extra=()):
        self.head(status, kind, len(data), extra)
        if self.command != 'HEAD':
            self.wfile.write(data)

    def refuse(self, status, text):
        self.close_connection = True
        self.reply(status, 'text/plain; charset=utf-8', text.encode(), [('Connection', 'close')])

    def ours(self):
        """Only this page may ask: a foreign site that points its name at 127.0.0.1 has another Host or Origin."""
        port = self.server.server_address[1]
        hosts = {f'127.0.0.1:{port}', f'localhost:{port}'}
        origin = self.headers.get('Origin')
        return self.headers.get('Host') in hosts and (origin is None or origin in {f'http://{host}' for host in hosts})

    def do_GET(self):
        if not self.ours():
            return self.refuse(403, 'refused\n')
        test = self.server.test
        if self.path in PAGE:
            name, kind = PAGE[self.path]
            return self.reply(200, kind, (HERE / name).read_bytes())
        if self.path == '/api/state':
            return self.reply(200, 'application/json', json.dumps(test.state()).encode())
        if self.path == '/api/session':
            about = {'session': test.session, 'mark': test.mark}
            return self.reply(200, 'application/json', json.dumps(about).encode())
        match = re.fullmatch(r'/clip/([A-Za-z0-9_-]{1,64})\.mp4', self.path)
        file = test.open_clip(match.group(1)) if match else None
        if file is None:
            return self.refuse(404, 'not found\n')
        with file:
            self.send_clip(file)

    do_HEAD = do_GET

    def send_clip(self, file):
        size = os.fstat(file.fileno()).st_size
        part = parse_range(self.headers.get('Range'), size)
        if part is False:
            return self.reply(416, 'text/plain', b'', [('Content-Range', f'bytes */{size}')])
        first, last = part or (0, size - 1)
        extra = [('Accept-Ranges', 'bytes')]
        if part:
            extra.append(('Content-Range', f'bytes {first}-{last}/{size}'))
        left = last - first + 1
        self.head(206 if part else 200, 'video/mp4', left, extra)
        if self.command == 'HEAD':
            return
        file.seek(first)
        try:
            while left > 0:
                data = file.read(min(CHUNK, left))
                if not data:
                    self.close_connection = True
                    break
                self.wfile.write(data)
                left -= len(data)
        except (BrokenPipeError, ConnectionResetError, TimeoutError):
            self.close_connection = True

    def do_POST(self):
        if not self.ours():
            return self.refuse(403, 'refused\n')
        if self.path != '/api/save':
            return self.refuse(404, 'not found\n')
        length = self.headers.get('Content-Length', '')
        if not length.isdigit() or int(length) > MAX_BODY:
            return self.refuse(413, 'too long\n')
        if not self.headers.get('Content-Type', '').startswith('application/json'):
            return self.refuse(415, 'JSON only\n')
        try:
            self.server.test.save(json.loads(self.rfile.read(int(length))))
        except (ValueError, TypeError, RecursionError) as error:
            return self.refuse(400, f'{error}\n')
        self.reply(200, 'application/json', b'{"saved":true}')


class Server(ThreadingHTTPServer):
    daemon_threads = True
    # On Windows this would let two servers have one port; elsewhere it only forgives a port just left.
    allow_reuse_address = os.name != 'nt'

    def __init__(self, test, port):
        super().__init__(('127.0.0.1', port), Handler)
        self.test = test

    def handle_error(self, request, client_address):
        if not isinstance(sys.exc_info()[1], (ConnectionError, TimeoutError)):
            super().handle_error(request, client_address)


def check(test, say=print):
    """Says what is wrong with the clips; they are named by their ids only. Returns whether all is in order."""
    missing, makes, sizes = 0, {}, set()
    for clip in sorted(test.ids):
        file = test.open_clip(clip)
        if file is None:
            say(f'missing: {clip}')
            missing += 1
            continue
        file.close()
        path = test.clips / f'{clip}.mp4'
        sizes.add(path.stat().st_size)
        try:
            make = tuple(mp4.describe(path).items())
        except (struct.error, IndexError, ZeroDivisionError):
            make = (('unreadable', True),)
        makes.setdefault(make, []).append(clip)
    for make, clips in sorted(makes.items(), key=lambda item: -len(item[1])):
        say(f'{len(clips)} clips: ' + ', '.join(f'{name} {value}' for name, value in make)
            + ('' if len(clips) > 5 else '   ' + ' '.join(clips)))
    if len(makes) > 1:
        say('The clips are not all of one make (see above).')
    if len(sizes) > 1:
        say('The files differ in size, which could tell clips apart; "check" makes them equal.')
    say(f'{len(test.pairs)} pairs, {len(test.ids)} clips, {missing} missing, '
        f'{sum(row["choice"] is not None for row in test.answers.values())} answered in {test.path}')
    return missing == 0 and len(makes) == 1


def running(port):
    """What a server of this kind on the port says it runs, or None."""
    try:
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(f'http://127.0.0.1:{port}/api/session', timeout=3) as answer:
            data = json.load(answer)
        return data if isinstance(data, dict) else None
    except (OSError, ValueError):
        return None


def open_test(root, session, answers):
    if not ID.fullmatch(session):
        raise SettingsError('a session name has only A-Z a-z 0-9 _ -')
    try:
        return Test(root, session, answers)
    except (OSError, ValueError) as error:
        raise SettingsError(f'pairs.json cannot be used: {error}') from error


def serve(root, port, session, answers, only_check=False, show=False, trial=False):
    """Shows the test until it is interrupted. If a server runs on the port already, the same test, session and answers
    are opened and anything else is refused. But for a trial all clips have to be there: answers seal the pairs."""
    test = open_test(root, session, answers)
    if only_check:
        return check(test)

    def tell(where):
        print(f'http://127.0.0.1:{where}/', flush=True)
        if show:
            webbrowser.open(f'http://127.0.0.1:{where}/')

    try:
        server = Server(test, port)
    except OSError as error:
        if error.errno != errno.EADDRINUSE:
            raise
        there = running(port)
        if there and there.get('mark') == test.mark:
            print('It is already running.', flush=True)
            tell(port)
            return True
        who = f'another run of this page (session "{there.get("session")}")' if there else 'another program'
        raise SettingsError(f'Not started: port {port} is used by {who}. End that first, so that no answers go to the '
                            'wrong place.') from error
    ready = check(test)
    with server:
        if not ready and not trial:
            raise SettingsError('Not started: the clips are not in order, see above. "film" and "check" come first; '
                                '"--trial" shows the page as it is.')
        tell(server.server_address[1])
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
    return True
