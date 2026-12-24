#!/usr/bin/env python3
"""Runs the game without a visible window and drives it.

    python3 tools/playtest.py start
    python3 tools/playtest.py run version
    python3 tools/playtest.py screenshot menu.png
    python3 tools/playtest.py stop

`python3 tools/playtest.py --help` lists the commands.
"""
from pathlib import Path
import sys

# The playtest package beside this file; a package is found before a module of the same name.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from playtest.cli import main  # noqa: E402

if __name__ == '__main__':
    sys.exit(main())
