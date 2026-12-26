"""Copy the production view message handler and sound stop, without changing them."""
from pathlib import Path
import sys


def function(path, signature):
    text = path.read_text(encoding="cp1252")
    assert text.count(signature) == 1, signature
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


engine = Path(sys.argv[1])
Path(sys.argv[2]).write_text("\n\n".join([
    function(engine / "cl_parsefn.cpp", "void CL_Parse_SetView()"),
    function(engine / "snd_dma.cpp", "void S_StopSound( int entnum, int entchannel )"),
]) + "\n")
