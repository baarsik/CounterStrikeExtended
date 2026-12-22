"""Copy the actual speak commands and their constants from the sound engine."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_bytes().decode("cp1252").replace("\r\n", "\n")
first = source.index("constexpr int SOUND_CONSOLE_FILENAME_BYTES")
constants = source[first:source.index("void S_SoundInfo_f()", first)]
start = source.index("static std::uint32_t SoundProfileMilliseconds()")
commands = source[start:source.index("void S_PrintStats()", start)]
Path(sys.argv[2]).write_text(constants + commands, encoding="utf-8")
