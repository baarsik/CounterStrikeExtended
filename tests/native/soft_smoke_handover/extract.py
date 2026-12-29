"""Extract the client library's smoke puff and weather and the engine's color call, without changing them."""
from pathlib import Path
import re
import sys

# The script of the client message tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'client_messages'))
sys.dont_write_bytecode = True
from extract import ENGINE, OUTPUT, TOKENS, function  # noqa: E402

CLIENT = ENGINE.parent / 'cstrike' / 'cl_dll'
SMOKE = ('SoftSmoke_SetEngineFactory', 'CreateGasSmoke', 'CreateGasInside', 'CPartSmokeGrenade::Force',
         'CPartSmokeGrenade::Think', 'CPartSmokeGrenade::Draw', 'CPartWeather::Draw', 'HUD_DrawTransparentTriangles')
WEATHER = ('WaterEntryPoint', 'CPartRainDrop::Think', 'CPartRainDrop::Touch', 'CPartSnowFlake::Think',
           'CPartSnowFlake::Touch', 'CPartGrassPiece::Think', 'CPartWind::Think')


def namespaces(source):
    """All unnamed namespaces in the source."""
    for match in re.finditer(r'^namespace \{', source, re.M):
        depth = 0
        for token in TOKENS.finditer(source, match.end() - 1):
            depth += (token[0] == '{') - (token[0] == '}')
            if depth == 0:
                yield source[match.start():token.end()]
                break


tri = (CLIENT / 'tri.cpp').read_text(encoding='cp1252')
helpers = [block for block in namespaces(tri) if 'softSmoke' in block]
if len(helpers) != 1:
    raise ValueError(f'tri.cpp: expected one block of helpers for soft smoke, found {len(helpers)}')
(OUTPUT / 'client_smoke.inc').write_text(
    '\n\n'.join(helpers + [function(tri, name, 'tri.cpp') for name in SMOKE]) + '\n')

weather = (CLIENT / 'z_weather.cpp').read_text(encoding='cp1252')
(OUTPUT / 'client_weather.inc').write_text(
    '\n\n'.join(function(weather, name, 'z_weather.cpp') for name in WEATHER) + '\n')

triangle = (ENGINE / 'r_triangle.cpp').read_text(encoding='cp1252')
(OUTPUT / 'engine_color.inc').write_text(function(triangle, 'tri_GL_Color4f', 'r_triangle.cpp') + '\n')
