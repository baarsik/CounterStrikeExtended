"""Extract the small production functions that demo playback calls in files that are too large to compile whole."""
from pathlib import Path
import re
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
# The script of the client message tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'native' / 'client_messages'))
sys.dont_write_bytecode = True
from extract import function  # noqa: E402

GROUPS = [
    ('common.cpp', ['Q_CompareIgnoreCase', 'Q_strcmp', 'Q_strlen', 'Q_strcpy', 'Q_strncmp', 'Q_strncpy',
                    'Q_strcasecmp', 'Q_strstr', 'Q_atoi', 'Q_atof', 'COM_FileExtension', 'COM_StripExtension',
                    'COM_DefaultExtension',
                    'COM_HasFileExtension', 'COM_AddExtension', 'COM_FileBase_s', 'COM_FileBase',
                    'COM_NormalizeAngles']),
    ('mathlib.cpp', ['VectorMA']),
    ('tmessage.cpp', ['SetDemoMessage']),
    ('cl_parse.cpp', ['CL_GetSentenceName']),
    ('cl_parsefn.cpp', ['CL_FindEmptyEvent', 'CL_FindUnreliableEvent', 'CL_QueueEvent']),
]

parts = re.findall(r'^static constexpr int (?:STRING_NOT_EQUAL|CASE_INSENSITIVE_COMPARE_LIMIT) = [^;]*;',
                   (ENGINE / 'common.cpp').read_text(encoding='cp1252'), re.M)
for path, names in GROUPS:
    source = (ENGINE / path).read_text(encoding='cp1252')
    parts += [function(source, name, path) for name in names]
(OUTPUT / 'demo_helpers.inc').write_text('\n\n'.join(parts) + '\n')
