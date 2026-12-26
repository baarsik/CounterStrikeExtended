"""Extract the split packet code of net_ws.cpp and the message functions of common.cpp."""
from pathlib import Path
import re
import sys

ENGINE = Path(sys.argv[1])
OUTPUT = Path(sys.argv[2])
# The script of the server tests has the function that finds a definition. It reads the same arguments.
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'native' / 'server_hardening'))
sys.dont_write_bytecode = True
from extract import function  # noqa: E402

FUNCTIONS = [
    ('common.cpp', [
        'SZ_Clear', 'SZ_GetSpace', 'SZ_Write', 'SZ_HasSpace', 'MSG_WriteByte', 'MSG_WriteShort', 'MSG_WriteLong',
        'MSG_WriteString', 'MSG_WriteBuf', 'MSG_BeginReading', 'MSG_ReadByte', 'MSG_ReadShort', 'MSG_ReadLong',
        'MSG_ReadString', 'COM_FixSlashes', 'Q_strlwr', 'Q_strncpy', 'Q_strncpy_s']),
    ('sv_main.cpp', ['Q_stristr', 'IsSafeFileToDownload']),
    ('net_ws.cpp', ['NET_CompareAdr']),
]
# Everything from the first text to the second.
BLOCKS = [
    ('#pragma pack( push, 1 )', 'void SockadrToNetadr('),
    ('constexpr int MAX_RECEIVE_PACKET_BYTES', 'typedef struct packetlag_s'),
    ('// Split long packets.', 'typedef struct net_messages_s'),
    ('static LONGPACKET gNetSplit;', 'static net_messages_t* messages'),
    ('qboolean NET_GetLong(', 'qboolean NET_QueuePacket('),
]

sources = {path: (ENGINE / path).read_text(encoding='cp1252') for path, _ in FUNCTIONS}
bodies = re.findall(r'^static constexpr int MESSAGE_\w+ = [^;]*;', sources['common.cpp'], re.M)
bodies += [function(sources[path], name, path) for path, names in FUNCTIONS for name in names]
network = sources['net_ws.cpp']
for first, last in BLOCKS:
    start = network.index(first)
    bodies.append(network[start:network.index(last, start)])
(OUTPUT / 'network_functions.inc').write_text('\n\n'.join(bodies) + '\n')
