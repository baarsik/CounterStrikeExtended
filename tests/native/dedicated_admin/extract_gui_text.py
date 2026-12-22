"""Copy the player-ban command and the VGUI debug printers verbatim, without their GUI dependencies."""
import pathlib
import sys

debug_source = pathlib.Path(sys.argv[1])
admin_source = pathlib.Path(sys.argv[2])


def function(text, signature):
    start = text.index(signature)
    end = text.index('\n}\n', start) + len('\n}\n')
    return text[start:end]


admin = admin_source.read_text(errors='surrogateescape')
vgui = debug_source.read_text(errors='surrogateescape')
limit = next(line for line in vgui.splitlines() if line.startswith('#define MAX_DEBUG_MESSAGE'))
pathlib.Path(sys.argv[3]).write_text('\n'.join([
    limit,
    function(admin, 'static bool ParseIPAddress( const char* text )'),
    function(admin, 'void CPlayerPanel::AddBanByID( const char* id, const char* newtime )'),
    function(vgui, 'void CVGui::DPrintf( const char* format, ... )'),
    function(vgui, 'void CVGui::DPrintf2( const char* format, ... )')]), errors='surrogateescape')
