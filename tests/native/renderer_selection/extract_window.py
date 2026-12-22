"""Extract the engine's window and renderer startup, so the fixture runs it against real SDL and real devices."""
from pathlib import Path
import sys

source = Path(sys.argv[1]) / 'src/engine/sys_sdlwind.cpp'
text = source.read_text(encoding='latin-1')
begin = text.index('namespace {\nconstexpr int kStartupWindowWidth')
end = text.index('\nbool CGame::CreateGameWindow() {', begin)
Path(sys.argv[2]).write_text(text[begin:end], encoding='latin-1', newline='\n')
