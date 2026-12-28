"""Extract the client's side of the join watchdog, without changing it."""
from pathlib import Path
import sys

SOURCE = Path(sys.argv[1]).read_text(encoding='cp1252')


def between(start, end):
    if SOURCE.count(start) != 1:
        raise ValueError(f'expected one {start!r}, found {SOURCE.count(start)}')
    begin = SOURCE.index(start)
    return SOURCE[begin:SOURCE.index(end, begin)]


Path(sys.argv[2]).write_text('\n'.join([
    between('static cse::joinwatchdog::Watchdog cl_joinWatchdog;', '// Asks the server for status'),
    between('void CL_RestartJoinWatchdog() {', '\n/*\n=================\nCL_ReadPackets\n'),
]))
