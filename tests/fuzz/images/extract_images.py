"""Copy the image loaders out of source files that need a window, a renderer or a game to compile as a whole."""
from pathlib import Path
import sys


def read(name):
    # Latin-1 keeps every byte of the old files as it is.
    return (source / name).read_text(encoding="latin-1")


def function(text, signature):
    assert text.count(signature) == 1, signature
    start = text.index(signature)
    end = text.index("{", start) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def between(text, first, last):
    start = text.index(first)
    return text[start:text.index(last, start)]


def write(name, *parts):
    (output / name).write_text("\n\n".join(parts) + "\n", encoding="latin-1")


source = Path(sys.argv[1])
output = Path(sys.argv[2])
output.mkdir(parents=True, exist_ok=True)

warp = read("engine/gl_warp.cpp")
write("targa_and_sky.inc", between(warp, "typedef struct _TargaHeader", "void R_LoadSkys()"),
    function(warp, "void R_LoadSkys()"))

policy = read("engine/image_consistency.cpp")
write("image_policy.inc", policy[policy.index("namespace cse {"):])

write("map_picture.inc", function(read("engine/gl_rmain.cpp"), "model_t* R_LoadMapSprite("))

surface = read("engine/vgui_EngineSurfaceHW.cpp")
write("surface.inc", between(surface, "static constexpr unsigned int SURFACE_PIXEL_BYTES",
    "void EngineSurface::drawSetTextureRGBA("), function(surface, "void EngineSurface::drawSetTextureFile("))
