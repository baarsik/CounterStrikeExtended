"""Extract the production functions that draw a view and set its fog, without changing them."""
from pathlib import Path
import re
import sys

# The script of the client message tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'client_messages'))
sys.dont_write_bytecode = True
from extract import ENGINE, OUTPUT, function  # noqa: E402

CLIENT = ENGINE.parent / 'cstrike' / 'cl_dll'
VIEW = [
    ('mathlib.cpp', ['AngleVectors']),
    ('r_triangle.cpp', ['R_FogParams', 'R_RenderFog', 'R_RenderFinalFog']),
    ('gl_warp.cpp', ['R_DrawSkyBox']),
    ('gl_rmain.cpp', ['R_AdjustHorizontalFov', 'R_VerticalFov', 'R_ServerFarPlane', 'R_ViewRectangle', 'R_ViewSpread',
                      'R_SetupGL', 'R_SetupFrame', 'R_RenderScene', 'R_RenderView']),
]


def only(pattern, source, name):
    found = re.findall(pattern, source, re.M | re.S)
    if len(found) != 1:
        raise ValueError(f'{name}: expected {pattern} once, found it {len(found)} times')
    return found[0]


def read(folder, name):
    return (folder / name).read_text(encoding='cp1252')


parts = [only(r'^constexpr double kNearPlane = [^;]*;', read(ENGINE, 'gl_rmain.cpp'), 'gl_rmain.cpp'),
         only(r'^class StudioAdditiveFog \{.*?^\};', read(ENGINE, 'r_studio.cpp'), 'r_studio.cpp')]
for name, functions in VIEW:
    source = read(ENGINE, name)
    parts += [function(source, wanted, name) for wanted in functions]
(OUTPUT / 'engine_view.inc').write_text('\n\n'.join(parts) + '\n')

tri = read(CLIENT, 'tri.cpp')
# The first unnamed namespace has the limits of the fog.
constants = re.search(r'^namespace \{.*?^\}', tri, re.M | re.S)[0]
(OUTPUT / 'client_fog.inc').write_text(
    '\n\n'.join([constants] + [function(tri, name, 'tri.cpp')
                               for name in ('Fog_SetEngineFactory', 'RenderServerFog', 'RenderFog')]) + '\n')
