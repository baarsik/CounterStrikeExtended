"""Extract the production functions that receive, choose and set the game's fog, without changing them."""
from pathlib import Path
import re
import sys

# The script of the client message tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'client_messages'))
sys.dont_write_bytecode = True
from extract import ENGINE, OUTPUT, function  # noqa: E402

CLIENT = ENGINE.parent / 'cstrike' / 'cl_dll'

tri = (CLIENT / 'tri.cpp').read_text(encoding='cp1252')
constants = re.search(r'^namespace \{.*?^\}', tri, re.M | re.S)[0]
parts = [constants] + [function(tri, name, 'tri.cpp')
                       for name in ('Fog_SetEngineFactory', 'RenderServerFog', 'RenderFog')]
view = (CLIENT / 'view.cpp').read_text(encoding='cp1252')
parts.append(function(view, 'V_CalcRefdef', 'view.cpp'))
messages = (CLIENT / 'hud_msg.cpp').read_text(encoding='cp1252')
parts += [function(messages, name, 'hud_msg.cpp') for name in ('MsgFunc_InitHUD', 'MsgFunc_Fog')]
(OUTPUT / 'client_fog.inc').write_text('\n\n'.join(parts) + '\n')

triangle = (ENGINE / 'r_triangle.cpp').read_text(encoding='cp1252')
(OUTPUT / 'engine_fog.inc').write_text(
    '\n\n'.join(function(triangle, name, 'r_triangle.cpp') for name in ('R_FogParams', 'R_RenderFog')) + '\n')
