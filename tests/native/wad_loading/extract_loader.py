"""Copy an actual WAD loader without its engine includes, from its first definition on."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_bytes().decode("cp1252").replace("\r\n", "\n")
Path(sys.argv[3]).write_text(source[source.index(sys.argv[2]):], encoding="utf-8")
