"""Copy the actual sequence parser without its engine includes."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_bytes().decode("cp1252").replace("\r\n", "\n")
start = source.index("#if !defined( _WIN32 )")
Path(sys.argv[2]).write_text(source[start:], encoding="utf-8")
