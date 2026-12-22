"""Extract the production connect, disconnect and redirect code, without changing it."""
from pathlib import Path
import sys

SOURCE = Path(sys.argv[1]).read_text(encoding='cp1252')
OUTPUT = Path(sys.argv[2])


def between(start, end):
    if SOURCE.count(start) != 1:
        raise ValueError(f'expected one {start!r}, found {SOURCE.count(start)}')
    begin = SOURCE.index(start)
    return SOURCE[begin:SOURCE.index(end, begin)]


# Reference sources from before the fix redirect with the connect command.
connect = 'static void CL_ConnectToServer( bool startsRedirect )\n{'
if connect not in SOURCE:
    connect = 'void CL_Connect_f()\n{'
redirect_command = '' if 'static void CL_Redirect_f()' in SOURCE else 'static void CL_Redirect_f() {\n    std::abort();\n}'
redirect = between('\tcase S2C_REDIRECT:', '\tcase S2C_CONNREJECT:')
OUTPUT.write_text('\n\n'.join([
    between('class ConnectionPreparationScope final {', '\n};') + '\n};',
    between('void CL_Disconnect()\n{', '\nvoid CL_ClearClientState()'),
    between(connect, '\nstatic void CL_ServiceChallenge()'),
    redirect_command,
    'void ReceiveRedirect( char* s )\n{\n\tchar* server;\n\tchar redirect[256];\n\n\tswitch ( s[0] )\n\t{\n'
    + redirect + '\t}\n}',
]) + '\n')
