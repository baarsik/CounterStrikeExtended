"""Copy the actual room effects, sentence word and channel mixing code."""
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


def section(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start)]


mix = Path(sys.argv[1]).read_text()
parts = [
    section(mix, "typedef short sample_t;", "void SND_ForceInitMouth("),
    section(mix, "static_assert( sizeof( portable_samplepair_t ) == 8 );", "void ResampleSfx("),
]
parts += [function(mix, signature) for signature in (
    'extern "C" void VOX_TrimStartEndTimes(',
    "int VOX_FPaintPitchChannelFrom8Offs(",
    "void SND_MoveMouth(",
    "void SND_PaintChannelFrom8(",
    "static void SND_PaintChannelFrom8Offs(",
    "static void SND_PaintChannelFrom16Offs(",
    "void S_MixChannelsToPaintbuffer(",
)]
Path(sys.argv[2]).write_text("\n\n".join(parts) + "\n")
