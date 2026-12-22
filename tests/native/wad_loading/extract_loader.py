"""Copy the actual WAD loader without its engine includes."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_bytes().decode("cp1252").replace("\r\n", "\n")
Path(sys.argv[2]).write_text(source[source.index("#define MAX_WADS"):], encoding="utf-8")
