from pathlib import Path
import hashlib
import json
import sys

repo = Path(sys.argv[1]).resolve()
output = Path(sys.argv[2]).resolve()
output.mkdir(parents=True, exist_ok=True)
rows = []
for name, relative, method in [
    ('base', 'src/engine/vgui2/BaseUISurface.cpp', 'void BaseUISurface::SetCursor('),
    ('wrap', 'src/engine/VGUI_EngineSurfaceWrap.cpp', 'void EngineSurfaceWrap::setCursor('),
]:
    data = (repo / relative).read_bytes()
    text = data.decode('latin1')
    begin = text.index(method)
    opening = text.index('{', begin)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    full = text[begin:end]
    (output / (name + '_full.inc')).write_bytes(full.encode('latin1'))
    block = full[full.index('    const bool useRawInput ='): -1]
    (output / (name + '_caller.inc')).write_bytes(block.encode('latin1'))
    rows.append(dict(relative=relative, method=method, source_sha256=hashlib.sha256(data).hexdigest(),
        full_method_sha256=hashlib.sha256(full.encode('latin1')).hexdigest(),
        tail_sha256=hashlib.sha256(block.encode('latin1')).hexdigest(),
        adaptation='Exact complete post-cursor-selection tail; typed game/cvar services supplied by fixture'))
(output / 'caller-source-pins.json').write_text(json.dumps(rows, indent=2) + '\n')

source = repo / 'src/engine/sys_sdlwind.cpp'
data = source.read_bytes()
text = data.decode('latin1')


def method_bodies(method):
    bodies = []
    offset = 0
    while True:
        begin = text.find(method, offset)
        if begin < 0:
            return bodies
        opening = text.index('{', begin)
        depth = 1
        end = opening + 1
        while depth:
            depth += (text[end] == '{') - (text[end] == '}')
            end += 1
        bodies.append(text[opening + 1:end - 1])
        offset = end


def only_body(method):
    bodies = method_bodies(method)
    assert len(bodies) == 1, (method, len(bodies))
    return bodies[0]


def bind_block(body):
    begin = body.index('#if INTPTR_MAX > INT32_MAX')
    end = body.index('#endif', begin) + len('#endif')
    return begin, end


startups = method_bodies('bool CGame::CreateGameWindow()')
shutdowns = method_bodies('bool CGame::Shutdown()')
assert len(startups) == len(shutdowns) == 2
software_startup, hardware_startup = startups
begin, end = bind_block(software_startup)
software_bind = software_startup[begin:end]
assert 'NativeMouseWindowState().Bind(m_hSDLWindow)' in software_bind
assert begin > software_startup.rfind('SDL_CreateWindow(')
assert end < software_startup.index('SDL_ShowWindow(')

# The hardware engine makes a window for each renderer it tries, in functions that CreateGameWindow reaches through
# OpenGameWindow. The bind must follow the window's creation and precede both renderers, which show the window.
hidden_window = only_body('SDL_Window* CreateHiddenWindow(')
attempt = only_body('bool TryRenderer(')
discard = only_body('void DiscardGameWindow(')
assert 'OpenGameWindow(' in hardware_startup
assert 'SDL_CreateWindow(' in hidden_window
assert 'SDL_WindowFlags flags = SDL_WINDOW_HIDDEN;' in hidden_window
assert 'SDL_ShowWindow(' not in hidden_window
assert text.count('SDL_CreateWindow(') == sum(body.count('SDL_CreateWindow(')
                                              for body in (software_startup, hidden_window))
begin, end = bind_block(attempt)
assert 'NativeMouseWindowState().Bind(target.window)' in attempt[begin:end]
hardware_bind = attempt[begin:end].replace('target.window', 'm_hSDLWindow')
assert begin > attempt.rindex('CreateHiddenWindow(')
for show in ('StartOpenGL(', 'StartGpuRenderer('):
    assert end < attempt.index(show)
    assert 'ShowGameWindow(' in only_body('bool ' + show)
assert 'ShowGameWindow(' not in attempt and 'SDL_ShowWindow(' not in attempt
assert software_bind == hardware_bind
# A failed attempt retires its window before the next one is made.
assert discard.index('NativeMouseWindowState().Invalidate(target.window)') < discard.index('SDL_DestroyWindow(')
shutdown_blocks = [body[body.index('#if defined(__APPLE__)'):body.index('    if (m_hSDLRenderer && m_bCreatedRenderer)')]
                   for body in shutdowns]
assert shutdown_blocks[0] == shutdown_blocks[1]
assert shutdown_blocks[0].index('RendererWillDestroy') < shutdown_blocks[0].index('NativeMouseWindowState().Invalidate')
(output / 'hidden_bind.inc').write_bytes(software_bind.encode('latin1'))
(output / 'shutdown_prefix.inc').write_bytes(shutdown_blocks[0].encode('latin1'))
(output / 'lifecycle-source-pins.json').write_text(json.dumps(dict(relative=str(source.relative_to(repo)),
    source_sha256=hashlib.sha256(data).hexdigest(), software_and_hardware_blocks_identical=True,
    bind_after_last_create_before_show=True, discarded_window_invalidated_before_destroy=True,
    font_retirement_before_invalidation=True,
    bind_sha256=hashlib.sha256(software_bind.encode('latin1')).hexdigest(),
    shutdown_prefix_sha256=hashlib.sha256(shutdown_blocks[0].encode('latin1')).hexdigest(),
    scope='Exact hook blocks and shutdown retirement section; preceding software ReleaseVideo and renderer lifecycle are outside fixture'), indent=2) + '\n')

text = (repo / 'src/engine/vgui2/BaseUISurface.cpp').read_text(encoding='latin1')
begin = text.index('    SetCursor(vgui2::dc_none);', text.index('void BaseUISurface::CalculateMouseVisible()'))
end = text.index('\n}\n', begin)
(output / 'base_no_popup.inc').write_text(text[begin:end])
