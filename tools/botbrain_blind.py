#!/usr/bin/env python3
"""A blind test: which of two short clips of play does a person like more, not knowing who plays?

    python3 tools/botbrain_blind.py new ~/tests/spring        a folder with a settings file to fill in
    python3 tools/botbrain_blind.py build reader clips client the programs that read recordings and film
    python3 tools/botbrain_blind.py record ~/tests/spring     plays and records the bots' games
    python3 tools/botbrain_blind.py pick ~/tests/spring       reads the recordings and draws the pairs
    python3 tools/botbrain_blind.py film ~/tests/spring       films them
    python3 tools/botbrain_blind.py check ~/tests/spring      holds every clip against its recording
    python3 tools/botbrain_blind.py replace ~/tests/spring    puts spare pairs in the place of faulty ones
    python3 tools/botbrain_blind.py serve ~/tests/spring      shows the pairs in the browser and saves the answers
    python3 tools/botbrain_blind.py analyze ~/tests/spring    says what the answers show, of answered pairs alone

docs/botbrain-blind-test.md describes each step and how to read the result. All but serve need numpy. Recording and
filming need macOS; serve and analyze do not.
"""
from pathlib import Path
import sys

# The botbrain_blind package beside this file; a package is found before a module of the same name.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from botbrain_blind.cli import main  # noqa: E402

if __name__ == '__main__':
    sys.exit(main())
