"""Copy the engine's player identity functions without their includes."""
from pathlib import Path
import sys

source = Path(sys.argv[1]).read_text(encoding="cp1252")
start = source.index("static std::uint64_t CL_GetDistinctSteamID(")
end = source.index("\n}\n", source.index("qboolean GetPlayerUniqueID("))
Path(sys.argv[2]).write_text(source[start:end + 3], encoding="utf-8")
