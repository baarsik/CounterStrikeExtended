"""Copy the parts of the mixer that play a sound and that the WAV loading tests replace."""
from pathlib import Path
import sys


def function(text, signature):
    assert text.count(signature) == 1, signature
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


mix = Path(sys.argv[1]).read_text()
signatures = (
    'extern "C" void SND_CloseMouth(',
    'extern "C" void VOX_TrimStartEndTimes(',
    'extern "C" void VOX_MakeSingleWordSentence(',
    "int VOX_FPaintPitchChannelFrom8Offs(",
    "void SND_MoveMouth(",
)
Path(sys.argv[2]).write_text("\n\n".join(function(mix, signature) for signature in signatures) + "\n")
