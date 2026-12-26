"""Copy the engine's player identity function without its includes."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_text(encoding="cp1252")
start = source.index("qboolean GetPlayerUniqueID(")
end = source.index("\n}\n", start)
Path(sys.argv[2]).write_text(source[start:end + 3], encoding="utf-8")
