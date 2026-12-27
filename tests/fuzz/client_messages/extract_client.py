"""Extract the production functions that the message handlers call in files that are too large to compile whole."""
from pathlib import Path
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
# The script of the client message tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'native' / 'client_messages'))
sys.dont_write_bytecode = True
from extract import function  # noqa: E402

GROUPS = [
    ('sv_main.cpp', ['Q_stristr', 'IsSafeFileToDownload']),
    ('cl_pred.cpp', ['CL_CheckPredictionError']),
    ('cl_main.cpp', ['CL_CleanFileName', 'CL_ClearCaches', 'CL_ClearClientState', 'CL_ReallocateDynamicData',
                     'CL_DeallocateDynamicData', 'CL_GetModelByIndex', 'CL_RemoveFromResourceList',
                     'CL_AddToResourceList', 'CL_MoveToOnHandList', 'CL_IsResourceIndexValid',
                     'CL_PrecacheResources', 'CL_RegisterResources', 'CL_RegisterCustomization', 'CL_ProcessFile',
                     'CL_SendResourceListBlock', 'CL_HudMessage', 'CL_AllocDlight', 'CL_AllocElight',
                     'CL_SignonReply']),
]

parts = []
for path, names in GROUPS:
    source = (ENGINE / path).read_text(encoding='cp1252')
    parts += [function(source, name, path) for name in names]
(OUTPUT / 'client_functions.inc').write_text('\n\n'.join(parts) + '\n')
