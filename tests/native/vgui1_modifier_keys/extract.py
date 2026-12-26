"""Extract the production modifier key handler, without changing it."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_text(encoding='latin1').replace('\r\n', '\n')
start = source.index('static void CheckModState(')
Path(sys.argv[2]).write_text(source[start:source.index('\n}\n', start) + 3], encoding='latin1')
