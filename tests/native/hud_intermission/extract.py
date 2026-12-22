"""Extract the production HUD functions that start a map and end an intermission, without changing them."""
from pathlib import Path
import re
import sys

client = Path(sys.argv[1])
output = Path(sys.argv[2])


def function(path, pattern):
    source = (client / path).read_text(encoding='latin1').replace('\r\n', '\n')
    found = re.search(r'^' + pattern + r'.*?^\}', source, re.M | re.S)
    return found.group() + '\n' if found else ''


# Sources from before the fix end the intermission only in Redraw.
leave = function('hud_redraw.cpp', r'void CHud::LeaveIntermission\(\)')
video = function('hud.cpp', r'void CHud ?:: ?VidInit\(')
if not video:
    raise ValueError('CHud::VidInit was not found')
output.write_text(leave + '\n' + video, encoding='latin1')
