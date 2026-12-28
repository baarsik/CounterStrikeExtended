"""Extract the client's side of the join watchdog and the functions that drive it, without changing them."""
from pathlib import Path
import sys

CLIENT = Path(sys.argv[1]).read_text(encoding='cp1252')
HOST = Path(sys.argv[2]).read_text(encoding='cp1252')


def between(source, start, end):
    if source.count(start) != 1:
        raise ValueError(f'expected one {start!r}, found {source.count(start)}')
    begin = source.index(start)
    return source[begin:source.index(end, begin)]


Path(sys.argv[3]).write_text('\n'.join([
    between(CLIENT, 'static cse::joinwatchdog::Watchdog cl_joinWatchdog;', '// Asks the server for status'),
    # The watchdog's functions, CL_ReadPackets and CL_ConnectClient
    between(CLIENT, 'void CL_RestartJoinWatchdog() {', '\nstatic void CL_Listen( char* address )\n{'),
    between(HOST, 'void Host_Reconnect_f()\n{', '\n/*\n==================\nHost_Kill_f\n'),
]))
