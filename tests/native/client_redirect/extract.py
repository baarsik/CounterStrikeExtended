"""Extract the production connect, disconnect and redirect code, without changing it."""
from pathlib import Path
import re
import sys

SOURCE = Path(sys.argv[1]).read_text(encoding='cp1252')
OUTPUT = Path(sys.argv[2])


def between(start, end):
    if SOURCE.count(start) != 1:
        raise ValueError(f'expected one {start!r}, found {SOURCE.count(start)}')
    begin = SOURCE.index(start)
    return SOURCE[begin:SOURCE.index(end, begin)]


# Reference sources from before the fix do not have the flag for a queued redirect.
queued = re.search(r'^static bool cl_redirectQueued[^;]*;', SOURCE, re.M)
redirect = between('\tcase S2C_REDIRECT:', '\tcase S2C_CONNREJECT:')
OUTPUT.write_text('\n\n'.join([
    queued.group() if queued else '',
    between('class ConnectionPreparationScope final {', '\n};') + '\n};',
    between('void CL_Disconnect()\n{', '\nvoid CL_ClearClientState()'),
    between('void CL_Connect_f()\n{', '\nstatic void CL_ServiceChallenge()'),
    'void ReceiveRedirect( char* s )\n{\n\tchar* server;\n\tchar redirect[256];\n\n\tswitch ( s[0] )\n\t{\n'
    + redirect + '\t}\n}',
]) + '\n')
