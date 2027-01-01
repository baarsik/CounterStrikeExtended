"""The command line of the blind test. Each step loads only what it needs, so that "serve" runs without numpy."""
import argparse
from pathlib import Path
import sys

from botbrain_blind import settings as tests
from botbrain_blind.settings import Folder, SettingsError

PARTS = ('reader', 'clips', 'client')


def arguments(argv):
    parser = argparse.ArgumentParser(prog='botbrain_blind.py', description='A blind test of which play is liked more.',
                                     epilog='docs/botbrain-blind-test.md describes each step.')
    steps = parser.add_subparsers(dest='step', required=True, metavar='step')

    def step(name, words, needs_folder=True):
        one = steps.add_parser(name, help=words, description=words)
        if needs_folder:
            one.add_argument('folder', type=Path, help='the folder of the test')
        return one

    step('new', 'make a folder with a settings file to fill in')
    one = step('build', 'build the programs that read recordings and film', needs_folder=False)
    one.add_argument('parts', nargs='+', choices=PARTS)
    one = step('record', "play and record the bots' games")
    one.add_argument('--at-once', type=int, default=2, help='games side by side (default: 2)')
    one.add_argument('--dry-run', action='store_true', help='only say what would be played')
    one = steps.add_parser('pick', help='read the recordings and draw the pairs')
    one.add_argument('folder', type=Path, nargs='?', help='the folder of the test')
    one.add_argument('--measures', action='store_true', help='only list what can be measured')
    one.add_argument('--again', action='store_true', help='draw new pairs and delete the clips filmed for the old ones')
    one = step('film', 'film the clips')
    one.add_argument('--dry-run', action='store_true', help='only say how much there is to film')
    one.add_argument('--no-spares', action='store_true', help='leave out the clips of spare pairs')
    one = step('check', 'hold every clip against its recording')
    one.add_argument('--again', action='store_true', help='also the clips that were checked before')
    one.add_argument('--sheets', type=int, metavar='N', help='also draw contact sheets of N clips')
    one.add_argument('--by-source', action='store_true', help='also say what the recordings of the sources differ in')
    step('replace', 'put spare pairs in the place of pairs with a faulty clip')

    one = step('serve', 'show the pairs in the browser and save the answers')
    one.add_argument('--port', type=int, help='instead of the one in the settings')
    one.add_argument('--session', default='first', help='name of the answers (default: first); the same goes on')
    one.add_argument('--answers', type=Path, help='another folder for the answers')
    one.add_argument('--trial', action='store_true', help='try the page: answers go to trial/ and never count')
    one.add_argument('--check', action='store_true', help='only look whether pairs and clips are in order')
    one.add_argument('--open', action='store_true', help='open the page in the browser')

    one = step('analyze', 'say what the answers show, of answered pairs alone')
    one.add_argument('--session', default='first', help='name of the answers (default: first)')
    one.add_argument('--answers', type=Path, help='another folder of the answers')
    one.add_argument('--pairs-until', type=int, metavar='N', help='only the first N pairs that were shown')
    one.add_argument('--json', type=Path, metavar='FILE', help='write all numbers to this file as well')
    one.add_argument('--power', action='store_true', help='only what a test with these settings can show')
    one.add_argument('--no-power', action='store_true', help='leave that out of the report')
    one.add_argument('--bots', nargs='+', metavar='NAME', help='which sources are bots, if the key does not say')
    one.add_argument('--chosen', nargs='*', metavar='MEASURE', help='measures named beforehand, if the key has none')
    return parser.parse_args(argv)


def serve(folder, options):
    from botbrain_blind import server
    port, session, answers = options.port, options.session, options.answers or folder.answers
    if port is None:
        # A test without settings, or one made elsewhere, is shown as well.
        port = tests.load(folder).page_port if folder.settings.exists() else tests.PORTS['page']
        port += options.trial
    if options.trial:
        session, answers = server.TRIAL, folder.root / server.TRIAL
    elif options.answers and not options.check and folder.pairs.exists():
        folder.note_answers(options.answers)
    return server.serve(folder.root, port, session, answers, options.check, options.open, options.trial)


def analyze(folder, options):
    from botbrain_blind import analyze as analysis
    if options.power:
        analysis.tell_plan(tests.load(folder))
        return True
    if options.pairs_until is not None and options.pairs_until < 1:
        raise SettingsError('--pairs-until: a whole number of at least 1')
    answers = (options.answers or folder.answers) / f'{options.session}.jsonl'
    out = analysis.analyze(folder, answers, options.pairs_until, options.bots, options.chosen, not options.no_power)
    analysis.tell(out)
    if options.json:
        analysis.write_report(out, options.json)
    return True


def run(options):
    if options.step == 'build':
        from botbrain_blind import programs
        programs.build(options.parts)
        return True
    if options.step == 'pick' and options.measures:
        from botbrain_blind.names import MEASURES
        for name, words in MEASURES.items():
            print(f'{name:<26} {words}')
        return True
    if options.folder is None:
        raise SettingsError('pick: which folder?')
    folder = Folder(options.folder)
    if options.step == 'new':
        tests.create(folder)
        print(f'Fill in {folder.settings}')
        return True
    if options.step == 'serve':
        return serve(folder, options)
    if options.step == 'analyze':
        return analyze(folder, options)
    if options.step == 'record':
        from botbrain_blind import record
        return record.record(folder, tests.load(folder), options.at_once, options.dry_run)
    if options.step == 'pick':
        from botbrain_blind import pick
        pick.pick(folder, tests.load(folder), options.again)
        return True
    if options.step == 'film':
        from botbrain_blind import film
        return film.film(folder, options.dry_run, not options.no_spares)
    if options.step == 'replace':
        from botbrain_blind import pick
        pick.replace(folder)
        return True
    from botbrain_blind import check
    good = check.check(folder, options.again)
    if options.by_source:
        check.tell_sources(folder)
    if options.sheets:
        check.sheets(folder, options.sheets)
    return good


def main(argv=None):
    options = arguments(argv)
    try:
        return 0 if run(options) else 1
    except (SettingsError, OSError, ModuleNotFoundError) as error:
        missing = isinstance(error, ModuleNotFoundError)
        print('this step needs numpy' if missing and error.name == 'numpy' else error, file=sys.stderr)
        return 1
