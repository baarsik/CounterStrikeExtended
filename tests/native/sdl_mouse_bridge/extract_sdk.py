"""Import unchanged pinned SDK bodies, with macro-only counting wrappers."""
from pathlib import Path
import hashlib
import json
import re
import sys

source = Path(sys.argv[1]).resolve()
output = Path(sys.argv[2]).resolve()
output.mkdir(parents=True, exist_ok=True)
expected = {
    "src/SDL.c": "ce6efdcd957525e450df6ff354334b1227cc350a053b418966391a64c4b8e334",
    "src/SDL_assert.c": "8088036bb52238b28a94bb6e86d82eddf945e76063a4a540f191c1660238d496",
    "src/video/SDL_video.c": "479fb0baa7df088a96c5c35d17697d1120319c2d2dbe838d48abe45645235c1b",
    "src/events/SDL_mouse.c": "ee8be75cb8366c2157f7202bf423a9292f9466904778c9e0cfd825f2ec65e28a",
    "src/events/SDL_mouse_c.h": "c501e50e2bcc6cfaefe0ee74e5825014e45379f5231371fa7c2ab5b3e1becfe1",
    "src/video/SDL_sysvideo.h": "e62ef1a5f983ce8c39b00530e46094169ef29e91ccb98cf839e538b382ac4939",
}
sha = lambda data: hashlib.sha256(data).hexdigest()
for relative, value in expected.items():
    assert sha((source / relative).read_bytes()) == value, relative

records = []
definitions = [
    ("src/SDL.c", "SDL_IsMainThread", "bool", "void", "", "FixtureMainCheck", "FixtureActualMain"),
    ("src/SDL.c", "SDL_WasInit", "Uint32", "SDL_InitFlags flags", "flags", "FixtureInitCheck", "FixtureActualInit"),
    ("src/video/SDL_video.c", "SDL_GetVideoDevice", "SDL_VideoDevice *", "void", "", "FixtureDeviceCheck", "FixtureActualDevice"),
    ("src/video/SDL_video.c", "SDL_OnVideoThread", "bool", "void", "", "FixtureVideoCheck", "FixtureActualVideo"),
    ("src/events/SDL_mouse.c", "SDL_GetMouse", "SDL_Mouse *", "void", "", "FixtureMouseCheck", "FixtureActualMouse"),
    ("src/events/SDL_mouse.c", "SDL_GetRelativeMouseMode", "bool", "void", "", "FixtureModeCheck", "FixtureActualMode"),
    ("src/SDL_assert.c", "SDL_GetDefaultAssertionHandler", "SDL_AssertionHandler", "void", "", "FixtureDefaultCheck", "FixtureActualDefault"),
    ("src/SDL_assert.c", "SDL_GetAssertionHandler", "SDL_AssertionHandler", "void **userdata", "userdata", "FixtureCurrentHandlerCheck", "FixtureActualCurrent"),
    ("src/SDL_assert.c", "SDL_SetAssertionHandler", "void", "SDL_AssertionHandler handler, void *userdata", "handler, userdata", "FixtureSetterCheck", "FixtureActualSetter"),
]
chunks = [re.search(r"^#define SDL_ALL_SUBSYSTEM_FLAGS[^\n]*", (source / "src/SDL.c").read_text(), re.M)[0]]
for relative, name, result, parameters, argument, counter, actual in definitions:
    path = source / relative
    data = path.read_bytes()
    text = data.decode()
    match = re.search(r"^(?:void|bool|Uint32|SDL_VideoDevice\s*\*|SDL_Mouse\s*\*|SDL_AssertionHandler)\s*" + name + r"\s*\([^;]*?\)\s*\{", text, re.M)
    assert match, name
    end = text.index("{", match.start()) + 1
    depth = 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    body = text[match.start():end]
    mapped = name + "_REAL" if name in ["SDL_IsMainThread", "SDL_WasInit", "SDL_GetDefaultAssertionHandler", "SDL_GetAssertionHandler", "SDL_SetAssertionHandler"] else name
    prefix = "" if result == "void" else "return "
    chunks += [f"#define {mapped} {actual}", body, f"#undef {mapped}",
               f"{result} {mapped}({parameters}) {{\n    ++fixtureCounts[{counter}];\n    {prefix}{actual}({argument});\n}}"]
    records.append(dict(relative=relative, name=name, source_sha256=sha(data), body_sha256=sha(body.encode()),
                        adaptation="Unchanged body text; macro-only name redirection and external counting wrapper"))
license_text = (source / "src/events/SDL_mouse.c").read_text().split("#include", 1)[0]
(output / "sdk_bodies.inc").write_text(license_text + "\n\n".join(chunks) + "\n")
(output / "imported-sdk.json").write_text(json.dumps(records, indent=2) + "\n")
